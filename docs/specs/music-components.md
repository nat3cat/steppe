# Music components

A component is a small sample processor the musician writes once in a
straight-line subset of C++ and then uses like a built-in signal in music
code. This spec is the contract for the checked component core in
`libs/music/src/component.{h,cpp}`. Why it looks like this:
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
play(soft(saw(pitch), 300 + 2000 * velocity))
```

The Lua binding, plan node, renderer and Script Player export that use this
core are integrated separately; this document covers the language, the
checked form and the C++ interface they build on.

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
  ftom`. `abs`, `min`, `max`, `clamp`, `lerp` and `sign` are Script Player's
  definitions (for example `clamp(x, lo, hi)` is `x < lo ? lo : (hi < x ? hi : x)`),
  not `std::`'s.
- Comments (`//`, `/* */`) are allowed anywhere whitespace is and are
  dropped. Comment text may be any bytes; everything else must be ASCII.
- Names: letters, digits and `_`, at most 63 characters, not a C++ keyword,
  not a function or constant above, not `process`, `Processor`, `isFinite`,
  and not starting with `__` or `_` plus a capital. Every name is declared
  once (struct, fields, inputs and locals share one namespace).

Rejected, each with a hint: `if`/`else`/loops/`switch`, comparisons, `?:`,
`!`, `&`, `|`, `%`, `++`/`--`, arrays, pointers, member access, strings,
preprocessor lines, other types (`float`, `int`, `auto`, `bool`), other
methods, non-const locals, writes to inputs or locals, statements after
`return`, unknown names and functions, wrong argument counts, number
suffixes, hex and out-of-range literals, and any text after the closing `};`.

### Limits

| Limit | Value |
|---|---|
| Source text | 4096 bytes (`Component::kMaxSource`), for the musician's text and its canonical text alike |
| Inputs | 1–4 (`kMaxInputs`) |
| State fields | 0–16 (`kMaxState`) |
| Instructions | 128 (`kMaxInstructions`): each operator, call and distinct constant counts once |
| Nesting | 32 levels of parentheses, calls and signs (`kMaxDepth`), in the original and the canonical text |
| Name length | 63 bytes (`kMaxName`) |

The parser is a single bounded recursive-descent pass; it recurses only
through nesting, which `kMaxDepth` bounds. There is no syntax tree to walk
afterwards.

## Meaning of one sample

1. Inputs, the current state and `rate` are read.
2. Statements run in order. A state field read after an assignment sees the
   new value; all fields are stored together after `return` is computed, so
   `const double t = a; a = b; b = t;` swaps.
3. If the returned value or any written field is not finite, the output is
   `0` and *every* field returns to its initial value.
4. Then any field with magnitude below `1e-30` (`kTiny`) becomes exactly 0.

The interpreter (`Component::step`) and the generated Script Player body do
exactly this, with the same operation order. Both call the platform's `std::`
math (Script Player's runtime wraps the same functions), and the project
builds with `-ffp-contract=off`, so the two agree bit for bit on one
platform. As elsewhere in music code, results across operating systems are
as close as their math libraries.

## Errors

Every parse error has code `music.component`, a one-sentence message, a
non-empty hint and `loc` with line and column (1-based, bytes) counted from
the start of the component text. CRLF, LF and lone CR each end one line.
The caller adds the offset of the text inside the Lua source. Writer
errors (`writeBody`) use the same code with path `/names`.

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
are.

Canonical text can be longer and nest deeper than what the musician wrote
(`y=1;` becomes an indented `y = 1.0;` line; `- - x` becomes `-(-x)`, one
level deeper per pair). So that it always parses back, a component is
refused when its canonical text would pass either limit: "component's
checked text grows past the 4096-byte limit here", at the declaration or
statement that crossed it, or "expression nests too deeply once written
out", at the start of the expression. `luaLiteral()` returns the canonical text as a double-quoted Lua
string with `\\`, `\"` and `\n` escapes (any other control byte as a
three-digit decimal escape) for writing it back into a score.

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

    enum class Fn : std::uint8_t { Const, Add, Sub, Mul, Div, Neg, Sin, ..., Mtof, Ftom };
    struct Instruction { Fn fn; std::uint8_t a, b, c; double value; };

    std::string name;                 // struct name
    std::vector<std::string> inputs;  // process() parameters
    std::vector<std::string> fields;  // state field names
    std::vector<double> init;         // initial value per field
    std::string canonical;
    std::vector<Instruction> code;    // verified, straight-line
    std::vector<std::uint8_t> next;   // register with each field's new value
    std::uint8_t result;              // register returned

    bool operator==(const Component&) const;  // canonical text equality
    std::size_t instructionCount() const;
    void reset(std::span<double> state) const noexcept;
    double step(std::span<double> state, std::span<const double> in, double rate) const noexcept;

    struct Names {
        std::vector<std::string> inputs;  // one expression per input
        std::vector<std::string> state;   // one lvalue per field: ident(.ident)*
        std::string rate = "rate";        // expression
        std::string prefix;               // identifier for generated temporaries
        std::string output;               // identifier the body declares
    };
    Result<std::string> writeBody(const Names&, std::string_view indent = "") const;
    std::string luaLiteral() const;
};

Result<Component> parseComponent(std::string_view source);
}
```

- `step` allocates nothing (a fixed register array on the stack) and is
  `noexcept`. `state` holds `fields.size()` values and `in` holds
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

The caller chooses a `prefix` unique per use so several components (or
several uses of one) do not collide, and keeps each use's state in its own
lvalues, reset with the field initial values at note start.

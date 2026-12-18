# Music Lua

This page is the contract for the Lua library a [music code](music-code.md)
program sees. It covers the standard functions the sandbox provides, how
they differ from stock Lua 5.4, and the diagnostics for missing names and
options tables. Music functions (`play`, `sine`, `buffer`, `component`, ...)
are specified in [music code](music-code.md),
[music buffers](music-buffers.md), [inlets](music-inlets.md) and [music components](music-components.md).
The implementation is `libs/music/src/standard.cpp` and the sandbox setup in
`libs/music/src/compile.cpp`.

## Goals

Every function here is:

- **Deterministic.** The same source, context and seed give the same result
  on every platform, in every C locale, and on every run. Nothing depends on
  Lua's hash seed, table layout, the clock or object addresses.
- **Bounded.** Native work counts against the score's instruction budget
  (see [Budgets](#budgets)), and every string a function creates is subject to
  the same 4096-byte cap as `..`.
- **Inert.** No function exposes an address, a metatable, a loader, a
  protected call or a coroutine. The vendored Lua build is unchanged: these
  are bindings in one program's state, not changes to Lua.

## Available names

| Name | Notes |
| --- | --- |
| `assert`, `error`, `ipairs`, `select`, `type`, `tonumber` | Stock Lua |
| `math.*` | Stock Lua, except `math.random` and `math.randomseed` (below) |
| `pairs(t)` | Sorted keys (below) |
| `print(...)` | Writes to the report named `print` (below) |
| `tostring(v)` | Locale-free, never an address (below) |
| `table.insert`, `table.remove`, `table.concat`, `table.unpack`, `table.sort` | Raw access, Lua 5.4 argument rules; `sort` is stable |
| `string.format`, `string.len`, `string.sub`, `string.rep`, `string.upper`, `string.lower` | Also as methods: `s:format(...)` |

Not available: `next`, `rawget`, `rawset`, `rawlen`, `rawequal`, `unpack`,
`pcall`, `xpcall`, `setmetatable`, `getmetatable`, `load`, `loadstring`,
`dofile`, `require`, `package`, `io`, `os`, `debug`, `coroutine`, `utf8`,
`collectgarbage`, `_G`, the pattern functions (`string.find`, `match`,
`gmatch`, `gsub`), `string.byte`, `string.char`, `string.reverse`,
`table.move` and `table.pack`. Strings have a metatable whose only field
is `__index`, so `"10" + 1` is still an error.

## pairs

`pairs(t)` returns an iterator over a snapshot of `t`'s keys, sorted:

1. numbers, ascending (integers and floats compare by value);
2. strings, byte by byte (so `"B" < "_" < "a"`);
3. `false`, then `true`.

A key of any other type (a table, function, signal or buffer) is an error
(`music.arguments`), since it has no order that does not depend on an
address. Values are read when the loop reaches them, so assigning to an
existing key is visible and a key removed during the loop is skipped. A key
added during the loop is not visited. `pairs` accepts only tables.

## print and tostring

`tostring(v)` gives:

| Value | Text |
| --- | --- |
| `nil`, booleans | `nil`, `true`, `false` |
| integer | decimal, e.g. `42` |
| float | `%.14g` in the C locale, with `.0` added when it looks like an integer: `2.5`, `5.0`, `1e+15`; `inf`, `-inf`, `nan` |
| string | the string |
| table, function | `table`, `function` |
| signal, buffer, other userdata | `signal`, `buffer`, `userdata` |

`print(...)` joins `tostring` of its arguments with tabs and appends the
line to a report list named `print` (see `report` in
[music code](music-code.md)). Invalid UTF-8 bytes and NUL become `?`; a
line longer than 256 bytes keeps its first 253 bytes (on a character
boundary) followed by `...`. Printed lines count toward the report limits:
4096 values and 32 KiB of text across all reports, and the `print` list is
one of the 32 named reports. Using `report("print", ...)` and `print` in one
program is an error (`music.report`).

## table

All five functions require a real table as their first argument and use
raw access; they follow Lua 5.4's argument rules.

- `table.insert(t, v)` appends at `#t + 1`; `table.insert(t, pos, v)`
  shifts `t[pos..#t]` up, with `pos` in `1..#t+1`.
- `table.remove(t [, pos])` removes and returns `t[pos]` (default `#t`),
  shifting the rest down; `pos` may be `1..#t+1`, or `0`/`#t` for an empty
  list.
- `table.concat(t [, sep [, i [, j]]])` joins strings and numbers. Numbers
  use the `tostring` format above. Any other entry is an error naming it.
- `table.unpack(t [, i [, j]])` returns up to 999,999 values.
- `table.sort(t [, less])` is a **stable** merge sort, so elements that
  compare equal keep their order whatever the comparator. Without `less`,
  numbers compare by value and strings byte by byte; a mix, or other types,
  is an error with a hint to pass a comparator. `less(a, b)` is called like
  Lua's: return true when `a` must come before `b`.

## string

- `string.len(s)`, `string.sub(s, i [, j])`: as Lua (bytes, negative
  positions count from the end).
- `string.upper(s)`, `string.lower(s)`: ASCII letters only; other bytes are
  unchanged.
- `string.rep(s, n [, sep])`: as Lua; the result is capped at 4096 bytes.
  An empty `s` and `sep`, or `n ≤ 0`, give `""` at once, whatever `n` is.
- `string.format(fmt, ...)`: the conversions with one exact, locale-free
  meaning:

  | Conversion | Argument |
  | --- | --- |
  | `%d`, `%i` | integer (a float must be whole) |
  | `%x`, `%X`, `%o` | integer, as 64-bit two's complement |
  | `%c` | integer 0..255 |
  | `%f`, `%F`, `%e`, `%E`, `%g`, `%G` | number, C-locale digits; `inf`/`nan` |
  | `%s` | any value, via `tostring`; a precision truncates on a character boundary |
  | `%%` | none |

  Flags are `-`, `+`, space and `0`; width and precision have at most two
  digits. `%q`, `%a`, `%u`, `#` and longer widths are errors
  (`music.arguments`) whose hint lists what is supported. A missing argument
  is `bad argument #n to 'format' (no value)`.

## math.random

`math.random` follows Lua 5.4's interface over the score's seeded stream:

- `math.random()` is a float in `[0, 1)`;
- `math.random(m)` is an integer in `[1, m]`;
- `math.random(m, n)` is an integer in `[m, n]` (`interval is empty` if
  `m > n`);
- `math.random(0)` is an integer from all 64 bits.

Integer ranges are drawn without bias by rejection. `rand()` and
`math.random` share one stream, which starts from the item's `seed`. The
generator is not Lua's xoshiro, so numbers differ from stock Lua, but the
same seed always gives the same score.

`math.randomseed(n [, m])` restarts the shared stream from whole numbers
`n` and `m` (default 0); `math.randomseed(seed)` repeats the score's own
sequence. With no argument it is an error, since a score is always seeded
from its item.

## Budgets

Native work is charged to the 2,000,000-instruction budget of a
compilation, and exceeding it raises the same `music.limit` error
(`score instruction limit reached`) at the calling line. One unit is:

| Function | Units |
| --- | --- |
| `table.insert`, `table.remove` | one per element moved, at least one |
| `table.concat` | one per entry plus one per 64 bytes produced |
| `table.unpack` | one per value |
| `table.sort` | `n × (⌈log₂ n⌉ + 1)`, plus the comparator's own instructions |
| `pairs` | the table's slots (shared table-scan budget) plus `n × (⌈log₂ n⌉ + 1)` to sort keys |
| `tostring`, `print`, `string.*` | one plus one per 64 bytes produced |

Strings longer than 4096 bytes stop the program with `music.memory` (`a Lua
string would exceed 4096 bytes`), exactly as for `..`. Tables built by these
functions count toward the 8 MiB Lua heap.

## Diagnostics

**Missing names.** When a program calls or indexes a nil global, the hint
says what to write instead, for example `unpack` → `use table.unpack(list)`,
`pcall` → check values first, `os`/`io` → use `seed`, `beats` and
`sample_rate`, `next`/`rawget` → `pairs` or `ipairs`; any other unknown
global → `'name' is not defined here. Check the spelling, or define it
before this line`. Calling a missing library field (`table.move`,
`string.gsub`) or string method lists what each library provides.

**Options tables.** A bad value in an options table names the option, not
its internal slot: `play(v, 0, "C4", 1, {pan = 2})` gives
`bad option 'pan' to 'play' (pan must be -1..1)` with the call's list of
options as the hint. The same value given positionally keeps Lua's
`bad argument #n` wording.

**Mixed calls.** An options table together with positional optional
values, in either order (`play(v, 0, "C4", 1, .5, {pan = 1})` or
`play(v, 0, "C4", 1, {gain = 1}, .5)`), is `music.arguments`: `use one options
table or positional values, never both`.

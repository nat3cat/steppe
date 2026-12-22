# core-json and core-schema

`libs/core-json` (`supple::json`) and `libs/core-schema` (`supple::schema`), MIT. Every document and every command goes
through them. Not for the audio thread. The [format rules](../decisions/0009-text-formats.md) are a decision.

**The error messages are the product.** An agent that sends a wrong patch must be able to correct it from the error alone.

## Values

- Integers and doubles are different types that compare by value: `1 == 1.0`. `identical()` tells them apart.
- Objects keep the order of their members. Their keys can't be changed in place, and lookup is constant time from 16
  members on.
- Reading a const value from several threads is safe.
- `get.h` reads one member of a document that may have another shape and falls back quietly. Input that should be refused
  when it is wrong goes through core-schema.
- `null` never means anything in our documents, because a merge patch uses it to delete. Leave the member out.

## Parsing

Strict RFC 8259, with limits for depth, size and number of values. The last one is off unless the text comes from
outside.

An error has a code (`json.parse.*`), line and column, the line itself with a mark under the place, and a hint. The
mistakes people and models make have codes of their own: trailing commas, single quotes, comments, `NaN`, duplicate
keys, a byte order mark.

`patchDiagnostics` keeps the error codes that plug-ins built with older versions of the framework returned, for hosts that
compare them.

## Writing

`writeCanonical` is what we save: two spaces, members in their order, a list of plain values on one line if it fits in 100
columns, the shortest text that gives the same double back, always with a `.` or an exponent.

- **Parsing it gives the same value, and writing that gives the same bytes.** This is fuzzed. The exception is `-0.0`,
  which becomes `0.0`.
- Bytes that are not UTF-8 are replaced by U+FFFD. `write()` refuses if two keys become the same by that; the others keep
  the first.
- `write()` also refuses NaN and infinity. `writeCompact` and `writeCanonical` assert, and write `null` in a release build.

## Pointers, patches, differences

JSON Pointer is RFC 6901, merge patch is RFC 7396. `createMergePatch(a, b)` finds the smallest patch from a to b, and
fails if b contains a null, which a patch can't express. `diff` lists changes by path: lists of the same length by
index, others as a whole.

## Settings files

`config.h` loads the application's settings, one object with a `schema` for each file. **Loading never fails as a
whole.** What this version can't use is skipped, and every problem says which file and entry.

- A file that is damaged, of another format or from a newer version gives the defaults and one problem. A missing file, or
  an earlier major version, gives the defaults and none.
- A file with problems is copied to `<file>.bak` when it is loaded, so that the next save loses nothing. A copy is never
  overwritten; a different one becomes `<file>.2.bak`.

## Schemas

One declaration reads JSON into a C++ type, writes it back, checks it and exports JSON Schema (draft 2020-12), so these
can't disagree.

```cpp
auto filter = schema::object<FilterSpec>("filter")
    .doc("A resonant filter.")
    .field("cutoff", &FilterSpec::cutoff, number().range(20, 20000).unit(Unit::Hz)).defaultValue(1000.0)
    .field("drive", &FilterSpec::drive, number().range(0, 24).unit(Unit::dB))   // std::optional: may be missing
    .check([](const FilterSpec& f, CheckCtx& c) { /* rules between fields */ })
    .build();
```

- A field is required unless it is a `std::optional` or has a default. Defaults are written out, so that a saved
  document says what it means; `omitIfDefault()` is for the noisy ones.
- The order of the fields is the order in the file.
- **Decoding reports every problem at once**, each with its path, up to 50.
- Every error has a hint: the range with its unit, the closest name, the valid choices, or an example.
- A number with a unit also accepts text such as `"1.2 kHz"`. Integers are compared exactly.
- `any()` passes JSON through, `anyObject()` only objects.
- `retired("name")` accepts a member that older files have and the type no longer does. It is ignored and never written.
- In exported schemas an optional value has no `null`, though decoding accepts one.
- A built schema can't change and is safe to share between threads. Copies share their contents.

### Units

`units.h` in core-base has the closed list, with aliases (`k`, `sec`, `4:1`). Each dimension has one unit that is stored:
**Hz, ms** (never seconds), dB, LUFS, LU, st, ct, oct, % as 0 to 100, m, degrees, bpm, beats, samples. Octaves and
semitones are not converted into each other. `dBFS` is refused.

### Documents with a version

`DocumentType` reads and writes files with a `schema` member such as `supple.eq-patch/1.2`:

| The file is | Then |
|---|---|
| the same version, or an older minor | unknown members are errors |
| a newer minor | unknown members are warnings |
| an older major | it is migrated, one major at a time |
| a newer major | `document.too_new` |

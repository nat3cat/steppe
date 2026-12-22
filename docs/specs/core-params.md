# core-params

`libs/core-params` (`supple::params`), MIT. One table describes a plug-in's parameters; the host's view, texts, patches and
documentation come from it. Conversions are safe on the audio thread, texts and JSON are not. Why values are physical:
[ADR-0010](../decisions/0010-semantic-parameters.md).

## The table

A `ParamSpec` has an id, a key (`filter.cutoff`), a name, a group, a type (float, int, bool or enum), unit, range, default,
curve, tags, a one-sentence description and flags.

- **Ids and keys are permanent.** Saved projects contain them. New ones go at the end; old ones are never used again.
- **Tags** let an agent find "the brightness" of any plug-in: `role:brightness`, `role:level`, `role:attack` and so on, from
  a fixed list in `params.cpp`. `stage:<name>` and `macro` are free.
- `validateTable` checks a table, and every plug-in's tests call it. Integers stay within ±(2⁵³−1), so that they are exact as
  doubles. A logarithmic range starts above zero and covers at most 15 decades.

## Curves

`n` is the position from 0 to 1.

| Curve | |
|---|---|
| linear | `v = min + (max − min)·n` |
| log | `v = min·(max / min)^n` |
| pow *k* | `v = min + (max − min)·n^k` |
| bipolar *k* | the same on both sides of the middle |

A generic host sees the position for floats, and the value for integers, enums (their index) and bools.

- Converting there and back is exact to 10⁻⁹, and the ends are exact.
- Values outside the range are clamped here. NaN gives the default.

## Text and JSON

- `format` gives what people read: `1.20 kHz`, `+3.0 dB`, `Low-pass`, `off`.
- `parse` takes that back, and plain numbers, other units of the same kind, and an enum's key or label. It reads the whole
  text: `5 dBx` is an error.
- **Text and JSON are never clamped.** A value out of range is `params.out_of_range`, with the range in the hint. A
  tolerance of 10⁻⁹ at each end allows for rounding on the way.
- `describeTable` publishes the table as `supple.param-table/1.0`, and `fromDescription` reads another plug-in's.

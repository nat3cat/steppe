# core-params

`libs/core-params` (`supple::params`), MIT. How the host understands a plug-in's parameter: it reads the description from
the plug-in's [semantic schema](semantic-params-extension.md#the-schema-document), and from then on converts, shows and
reads values exactly as the plug-in does. Conversions are safe on the audio thread, texts and JSON are not. Why values are
physical: [ADR-0010](../decisions/0010-semantic-parameters.md).

## A description

`fromDescription` reads one entry of the schema's `params`:

| member | |
|---|---|
| `id` | the CLAP id |
| `name`, `group`, `description` | for people |
| `type` | `float`, `int`, `bool` or `enum` |
| `unit`, `min`, `max`, `default` | [physical](core-json.md#units); a default is written as its value is in a patch |
| `curve` | `linear`, `log`, `pow:<k>` or `bipolar:<k>` |
| `choices` | an enum's keys |
| `tags` | `role:brightness`, `role:level`, `role:attack` and so on, so that an agent finds "the brightness" of any plug-in; `stage:<name>` and `macro` |
| `flags` | `automatable`, `modulatable`, `readonly`, `hidden`, `off_at_min`, `bypass`, `periodic` |

- **Ids and keys are permanent**, because saved projects contain them.
- Integers stay within ±(2⁵³−1), so that they are exact as doubles.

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

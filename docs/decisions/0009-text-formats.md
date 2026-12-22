# ADR-0009: Canonical JSON with a schema field, and merge patches

## Decision

- Projects, patches, presets and reports are strict JSON in UTF-8. MIDI has a notation of its own
  (`docs/specs/notation.md`).
- The first member is `"schema": "supple.<type>/<major>.<minor>"`. Unknown members are errors with a
  suggestion, except in a newer minor version, where they are warnings. An older major is migrated step by
  step; a newer one is refused. A project keeps sections it does not know.
- **The same content is the same bytes.** Members have a fixed order, numbers are the shortest text that
  reads back exactly, and lines break by one rule.
- Collections that are edited one at a time are objects keyed by id or name, not arrays.
- Partial updates are JSON Merge Patch (RFC 7396): `null` deletes, arrays are replaced whole. The result
  is checked as a whole before anything changes.

## Why

Files diff in git and in a branch review. Agents write JSON more reliably than anything we would invent,
and a small patch more reliably than a whole document. Strict members catch `"cuttoff"`.

## Alternatives

JSON5 and comments (every tool has another dialect), TOML and YAML (guessed types, indentation), a format
of our own (no schema tools), JSON Patch (addresses arrays by index, which goes wrong after one edit).

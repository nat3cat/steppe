# ADR-0010: Parameters in physical units, one place that converts

## Decision

- A parameter of ours is defined once: key, permanent CLAP id, name, unit, range, curve, tags and a
  sentence of help. Commands, patches and envelopes use the physical value, `1200` or `"1.2 kHz"`; enums
  use their names.
- **Other hosts see the position on the curve**, 0 to 1, as the CLAP value, with physical text. A straight
  envelope over a cutoff then sweeps evenly in pitch in every host.
- Steppe stores envelope points in physical units and interpolates between them on the curve. Modulation
  adds on the curve as well.
- `libs/core-params` owns every conversion, so the host, the plug-in, its editor and the reference agree.
- Third-party parameters keep the values and text the plug-in gives them. We invent no units.
- Ids, keys and curves are permanent: changing a curve changes what old automation sounds like.
- A synth with a changing structure has a fixed pool of typed parameters. Its patch is the interface, and
  its macros are what to automate.

## Alternatives

Physical values as CLAP values (a straight line over a logarithmic quantity in every other host), or
normalized values everywhere (knobs without meaning, which this exists to end).

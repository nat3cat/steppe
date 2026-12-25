# ADR-0096: Racks modulate anything through routes

The contracts are [automation](../specs/automation.md) and [rack](../specs/rack.md).

## Decision

- **A route takes a signal from a rack to a parameter**, with a depth. LFOs, envelope followers, random
  sources and macros are rack modules already, so there is no second system for them. The `modulate` command
  builds the rack for simple cases.
- **Modulation is added to the base value** and never replaces it. The fader, the automation and what is
  recorded stay the user's.
- **It arrives on time.** The signal and the audio it moves are compensated like a sidechain, on a 32-sample
  grid fixed to the song, so that playback, export and any block size agree.
- Mixer values are interpolated between grid points. Plug-ins that support modulation get it as such; others
  get it added to the value their automation sends.
- **A loop is refused:** a track cannot be modulated by what it feeds. A delay in the loop would sound
  different at every block size.
- Changing a depth or switching a route off does not rebuild the plan ([ADR-0060](0060-live-edits.md)).
- A plug-in that keeps changing its latency because of a modulated parameter loses those routes, with a warning.
- **Copying a take copies its routes.** Printing one prints the modulation. What cannot be copied is said.

## Alternatives

- **Modulators as objects of their own:** a second set of LFOs, and no way to patch them.
- **Writing modulation as automation:** overwrites what the user drew.

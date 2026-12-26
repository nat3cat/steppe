# ADR-0068: MIDI flows through a channel, between strips, and to and from devices

## Decision

- **A channel's effects share a MIDI bus.** It starts as the channel's notes. A plug-in that makes notes
  replaces it for the plug-ins behind it, or adds to it. Projects from before this keep the old behaviour,
  where only the first instrument hears MIDI (`chain_midi`).
- **MIDI sends** go from a channel or a rack's Note Out to channels, racks and devices, before or after the
  effects. They follow mute. They ignore solo, so that soloing an instrument does not silence what plays it.
- **Notes keep an identity** through all of it, so that each is ended exactly once: when its sender is
  muted, removed, frozen or switched. No event is ever sent twice.
- **Devices:** JACK's ports on Linux, CoreMIDI and WinMM elsewhere. Incoming messages are placed within the
  audio block by their timestamps, a block late rather than bunched up. Outgoing ones leave when their audio
  does: if a device needs them earlier than they exist, the audio waits.
- **Ports of one name are numbered** where a system lets two devices share it: "Keys (1)" and "Keys (2)", in the order
  of what the system knows the devices by. A route to "Keys" reaches both, and the one that is left when the other is
  unplugged answers to either number.
- Plugging in a device never interrupts playing; it is picked up at the next start. An input another program
  holds is skipped with a warning.
- **Ports are set up per computer**, not per project: on or off, an offset, what to reset on stop.
- When the engine stops it ends the notes it started and leaves other programs' notes alone.
- What a plug-in sends is the same in every isolation, including what is dropped when it sends too much.
  SysEx from plug-ins is not carried.

## Alternatives

- **MIDI on a thread of its own:** its timing would be the thread's and not the audio's.
- **One merged input:** routes could not choose a device.
- **Turning notes into MIDI messages on the way:** loses note ids and fine velocity.
- **Windows MIDI Services:** knows its devices by more than a name, but its kit is a preview for the newest
  Windows only, and the older interface has enough to tell identical devices apart.

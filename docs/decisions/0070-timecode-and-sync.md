# ADR-0070: Following and leading other machines

The contracts are [sync](../specs/sync.md) and [engine](../specs/engine.md).

## Decision

- **Following changes the speed, not the tempo map.** The master playrate
  ([ADR-0045](0045-master-playrate.md)) is moved until the song is where the master is, and jumps when it is
  far off. The project keeps its tempo, and recordings stay where they were made. The chase is never saved.
- One controller serves MIDI clock, MTC and LTC. It runs in the callback, where both times are exact.
- **While following, nothing renders ahead**, so that a locate is heard at once. A heavy project then has
  only the callback's time, as when monitoring.
- **Clock, MTC and LTC leave with the audio they describe**, latency included. A device that starts between
  two sixteenths waits for the next one, since Song Position cannot name anything finer. Nothing is sent
  during a count-in.
- **What follows Steppe is never left playing:** when the engine or the setting stops, Stop goes out first.
- An output on the same device as the master does not send the master its own clock.
- **The start time and frame rate belong to the project**, because picture and other machines agree on them
  per song. Which port or input to listen to belongs to the computer.
- Exports ignore sync.
- LTC uses libltc, LGPL, allowed in the application only.

## Alternatives

- **Editing the tempo map to follow:** changes the user's project.
- **Chasing on the main thread:** would compare positions taken at the screen's refresh.
- **An LTC decoder of our own:** level changes, reverse and varispeed are where it would spend its time.

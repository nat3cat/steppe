# A House on the Water

A five-piece band made from one piano recording, which the builder also makes.
`make_skater.py` builds **The Skater**, a duet for a bow drawn along one low A,
as a written score and as a MIDI performance. [Water
Piano](water-piano.instrument) opens on its own with **File → Open
instrument…**. Build it from the repository root with the engine, stock plug-ins and Script
Player built:

```sh
python3 docs/demos/house-on-the-water/make_session.py build/dev/host/engine/steppe-engine build/house-on-the-water
python3 docs/demos/house-on-the-water/make_skater.py build/dev/host/engine/steppe-engine build/skater
```

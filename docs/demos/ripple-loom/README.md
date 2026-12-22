# Ripple Loom

A rack sequencer ([wheel.cpp](wheel.cpp)) plays a music-code voice
([reed.lua](reed.lua)) inside the rack. Its notes and its slow control signal are
captured, and a score ([answer.lua](answer.lua)) answers both. Build it from the repository root with the engine, stock plug-ins and Script
Player built:

```sh
python3 docs/demos/ripple-loom/make_session.py build/dev/host/engine/steppe-engine build/ripple-loom
```

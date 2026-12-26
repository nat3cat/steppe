# A Show of Hands

A brass band in 5/4 made from one handclap. The branch `Silver` puts a coin in
the clap and all fifteen scores take on its sound. [Ovation](ovation.instrument)
opens on its own with **File → Open instrument…**. The builder needs about
500 MiB free.

Build the engine and plug-ins, including Script Player and the
[session readers](../../specs/session-readers.md) that preserve the original
mix. From the repository root, run

```sh
python3 docs/demos/show-of-hands/make_session.py build/dev/host/engine/steppe-engine build/show-of-hands
```

# Nobody Moves

Seven notes start together and last the whole piece; the tune is finger pressure
on keys that are already down. The branch `Mirror` swaps the low keys' curves
with the high ones. Play from the beginning, since there is only one attack.

Build the engine and plug-ins, including Script Player and the
[session readers](../../specs/session-readers.md) that preserve the original
mix. From the repository root, run

```sh
python3 docs/demos/nobody-moves/make_session.py build/dev/host/engine/steppe-engine build/nobody-moves
```

Open the project and choose **File → Project instruments… → Bring into this
studio** to install its players.

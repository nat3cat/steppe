# After Hours

Seven instruments from the other pieces play one tune live from the piano roll.
The branch `Your-turn` leaves bars 5–8 of **Mouth** empty for a solo of your
own.

Build the engine and plug-ins, including Script Player and the
[session readers](../../specs/session-readers.md) that preserve the original
mix. From the repository root, run

```sh
python3 docs/demos/after-hours/make_session.py build/dev/host/engine/steppe-engine build/after-hours
```

Open the project and choose **File → Project instruments… → Bring into this
studio** to install its players.

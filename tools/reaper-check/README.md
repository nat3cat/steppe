# REAPER check

Loads the built CLAPs in REAPER on Linux and checks that each one plays, bypasses, follows automation and
keeps its state. Run it before a release. It needs an installed REAPER and Python 3.10, no audio device, and
is not part of CTest; its own tests are (`tools.reaper-check.tests`).

```sh
python3 tools/reaper-check/check.py --build-dir build/dev
python3 tools/reaper-check/check.py --build-dir build/dev --editor       # also opens every editor; needs a display
python3 tools/reaper-check/check.py --build-dir build/dev --plugin com.suppleaudio.cirrus
python3 tools/reaper-check/check.py --reaper /usr/lib/REAPER/reaper --timeout 30
```

Results go to a new `build/reaper-check/<time>-<random>/`: `report.json`, logs, scripts, projects and WAVs.
The exit code is 0 only if everything passed. A CLAP without an entry in `CASES` fails, so a new plug-in
cannot be forgotten. The plug-ins in `build/<preset>/plugins/clap/` and the session readers in
`build/<preset>/plugins/sessions/` have separate
scan folders and private configurations. The check accepts a `--plugin` from either folder.

## What it checks

Each plug-in gets a four-second project at 48 kHz. Effects hear noise, a 1 kHz tone and bursts, instruments
four notes. REAPER saves and renders the project three times: with defaults, bypassed, and with one parameter
stepped at two seconds.

- The file has the right length, rate and channels, and no NaN or infinity.
- Defaults are audible. A neutral effect equals its bypass sample for sample; others differ from it. A
  bypassed instrument is silent.
- The automated step changes the level as the entry in `CASES` says, usually by -12 ±1 dB. For Cavern the step
  switches from a dry copy to a return without dry sound. For meters the saved envelope must leave every
  sample unchanged.
- A changed parameter survives saving and loading.

To add a plug-in, add its line to `CASES`: id, file name, kind, parameter, the two values in CLAP's
normalized range, and what to expect.

## It leaves your REAPER alone

The check starts its own instance with a private configuration: a dummy audio device, no MIDI, no JACK or
PulseAudio, and only the built CLAPs. It copies nothing of yours except the licence file, which stays in the
private folder. Before and after each start it compares your REAPER folder by content, and stops if
anything changed; editing your settings meanwhile trips this too. Every start has a time limit, and only
processes it started are ended.

Script Player shows up as **Smoke**, from its test library.

## REAPER facts worth knowing

- `GetFXEnvelope` takes REAPER's parameter index, not the CLAP id. The saved project has both
  (`<PARMENV index:id`). The index changes when parameters are added, so the check looks it up by name.
- Saving right after `TrackFX_SetParam` can store the plug-in's old state. Rendering once first delivers
  the edit.
- `linux_audio_mode=2` is the dummy device.

# Contributing

Thanks for looking at Steppe. [AGENTS.md](AGENTS.md) has the engineering rules;
they are the same for people and coding agents.

## Reporting a problem

Open an issue with:

- what you did, what you expected and what happened;
- the version or commit, your system and your audio setup (JACK or PipeWire,
  CoreAudio, WASAPI or ASIO; sample rate and buffer size);
- the smallest project that shows it. Projects are JSON, with their audio in the
  `media/` folder beside them;
- for a crash, the report from **Help > Crash reports…**;
- for a plug-in, its name, format, version and isolation mode.

Report security problems privately, as [SECURITY.md](SECURITY.md) says.

## Proposing a change

Open an issue first for anything bigger than a fix. Changing a file format, a
command, a protocol or a public header changes its spec in the same commit. A new
direction needs a [decision](docs/decisions/README.md).

A pull request does one thing. It comes with a test that fails without it, and
with the documents it makes untrue corrected. It passes `tools/ci/run-all.sh`, or
says which presets you ran. State what you ran and what you looked at.

Work done with an agent is welcome on the same terms: you own every line, and you
have run everything you say works.

## Licences

What you contribute takes the licence of the part it changes: GPL-3.0-or-later for
the DAW, MIT for `plugins/`, `modules/` and the libraries they use. It must be your
own: no code from GPL or AGPL projects, and no assets from proprietary software.

## Building, testing, releasing

[Building Steppe](docs/guides/building.md) covers the presets, the test switches,
[native CI](docs/guides/building.md#native-ci) and
[packages](docs/guides/building.md#packages).

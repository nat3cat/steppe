# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Coppice, measured through the built plugin (dsp.test): its default plays
its factory keys in tune from the root, a loop sustains a held note where
the same note without it has ended, a one-shot plays on after its key, the
keys past the last slice are silent, and a factory sample plays as the
same file does from disk."""

from harness import PLUGINS, note

# Params, and the A4 note's pitch (whole Hz, see hz_window). The keys
# sample is a C4.
PITCHES = [
    ({}, 440),
    ({"sample.transpose": 12}, 880),
    ({"sample.root": 69}, 261),
    ({"voice.oversampling": "x1"}, 440),
    ({"voice.oversampling": "x4", "filter.type": "ladder"}, 440),
    ({"sample.keytrack": False}, 261),
]


def check(t):
    # An A4 that is not 440 Hz is what these ask for, so dsp.test's problems
    # are not theirs.
    for params, hz in PITCHES:
        r = t.dsp(seconds=2, signals=["note"], patch={"params": params})
        t.pitch(f"{t.show(params)}: the A4 note", r.read("pitch"), hz)

    # How long the sound goes on after the key of the notes is up.
    def release(patch, notes):
        return t.dsp(seconds=4, notes=notes, patch=patch, clean=True).read("release")

    # The pad played at A4 runs out after 1.2 s: held for 2, it has ended by
    # the key's release unless it loops, and then it rings for the release, 100 ms.
    held = [note(69, 0.8, 0, 2)]
    pad = {"sample": "factory:pad.flac"}
    t.under("a held pad without a loop, after its key (ms)",
            release({"properties": pad, "params": {"sample.root": 48}}, held), 1)
    for loop in ("forward", "ping_pong"):
        t.within(f"a held pad looped {loop}, after its key (ms)",
                 release({"properties": pad, "params": {"sample.root": 48, "loop.mode": loop}}, held), 90, 110)
    # A one-shot plays the keys at A4, 2.4 s, whatever the key does.
    t.least("a one-shot of the keys at A4, after its key (ms)",
            release({"params": {"sample.mode": "one_shot"}}, [note(69, 0.8, 0, 0.1)]), 2000)

    # Sixteen slices of the break from C2 (36): the last on 51, nothing on 52
    # (a key with no slice, whose problems are not this check's).
    for key in (36, 51, 52):
        r = t.dsp(seconds=1, notes=[note(key, 0.8, 0, 0.2)],
                  patch={"properties": {"sample": "factory:break.flac"},
                         "params": {"sample.mode": "slice", "slice.by": "grid"}})
        if key == 52:
            t.silent("the break past its last slice, key 52", r.read("peak"))
        else:
            t.least(f"the break's slice on key {key}: peak (dBFS)", r.read("peak"), -60)

    # factory:keys.flac plays exactly as samples/keys.flac does from disk.
    levels = [t.dsp(seconds=2, signals=["notes"], patch={"properties": {"sample": source}}, clean=True)
              for source in ("factory:keys.flac", str(PLUGINS / "legacy" / "coppice" / "samples" / "keys.flac"))]
    factory, disk = ((r.read("peak"), r.read("rms")) for r in levels)
    t.ok("factory:keys.flac plays as the file does: peak/RMS (dBFS)", factory == disk, f"{factory} and {disk}")

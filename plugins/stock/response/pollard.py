# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Pollard, measured through the built plugin (dsp.test): its default kit
sounds on the keys from C2 to D#3 and nowhere else, a pad's tune moves its
sound by exactly that much, the closed hat chokes the open one, a gated pad
ends its release after its key, and a pad on an extra output leaves the
main one."""

from harness import PLUGINS, note

# Coppice's keys sample, a C4.
KEYS = PLUGINS / "legacy" / "coppice" / "samples" / "keys.flac"


def check(t):
    # One hit of a key with a patch, held some seconds. A key with no pad
    # is silent, so dsp.test's problems are not this check's.
    def hit(key, held, patch):
        return t.dsp(seconds=3, notes=[note(key, 0.8, 0, held)], patch=patch)

    # The default kit: a sound on each pad's key, 36 to 51, none just outside.
    for key in (35, 36, 38, 42, 46, 49, 51, 52):
        peak = hit(key, 0.1, {}).read("peak")
        if key in (35, 52):
            t.silent(f"key {key}, past the pads", peak)
        else:
            t.least(f"the default kit's pad on key {key}: peak (dBFS)", peak, -40)

    # Tune: the keys sample on pad 1, moved to A4 so the note signal measures
    # it, sounds at its own pitch (C4), an octave up, and 7.5 semitones up.
    for tune, hz in ((0, 261), (12, 523), (7.5, 403)):
        r = t.dsp(seconds=2, signals=["note"],
                  patch={"properties": {"pad1": str(KEYS)}, "params": {"pads.key": 69, "pad1.tune": tune}})
        t.pitch(f"pad 1 tuned {tune} st", r.read("pitch"), hz)

    # Choke: the open hat, then the closed hat 100 ms on. In their group the
    # open hat stops; out of it, it rings on long after both keys.
    hats = [note(46, 0.8, 0, 0.05), note(42, 0.8, 0.1, 0.05)]
    rings = {group: t.dsp(seconds=2, notes=hats, patch={"params": {"pad11.choke": group}}, clean=True).read("release")
             for group in ("group1", "off")}
    t.most("after the closed hat, the open hat choked rings (ms)", rings["group1"], 60)
    t.least("after the closed hat, the open hat not choked rings (ms)", rings["off"], 300)

    # Gated, the crash ends its 100 ms release after its key; one-shot, it plays on.
    gated = hit(49, 0.2, {"params": {"pad14.play": "gated", "pad14.release": 100}}).read("release")
    t.within("the gated crash sounds after its key (ms)", gated, 90, 110)
    t.least("the one-shot crash sounds after its key (ms)", hit(49, 0.2, {}).read("release"), 1000)

    # On Out 1, the kick leaves the main output.
    t.silent("the kick on Out 1, on the main output", hit(36, 0.1, {"params": {"pad1.output": "out1"}}).read("peak"))

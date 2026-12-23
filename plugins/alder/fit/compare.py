# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Compare paired recording and model probes, without pooling different notes."""

import argparse
from pathlib import Path

import numpy as np


def identities(rows):
    return list(zip(rows["piano"], rows["key"], rows["velocity"]))


def compare(source, model):
    lookup = dict(zip(identities(source), range(len(source["key"]))))
    try:
        take = np.array([lookup[name] for name in identities(model)])
    except KeyError as exc:
        raise SystemExit(f"No matching recording for {exc}. Use the full reference cache.") from exc
    reference = {k: source[k][take] for k in ("cents", "b", "centroid_hit", "centroid_tone", "env")}

    def differences():
        yield "Pitch (cents)", model["cents"] - reference["cents"]
        for k, title in (("b", "Stiffness (%)"),
                         ("centroid_hit", "Attack centroid (%)"),
                         ("centroid_tone", "Tone centroid (%)")):
            yield title, 100 * (model[k] / reference[k] - 1)
        # Subtract each note's own early level. Recording gains differ and
        # several source sets have no shared reference for playback level.
        delta = model["env"] - reference["env"]
        for i, label in enumerate(("340 ms", "840 ms", "1800 ms"), 2):
            yield "Decay at " + label + " (dB)", delta[:, i] - delta[:, 1]

    for piano in ("grand", "old", "studio"):
        use = model["piano"] == piano
        if not use.any():
            continue
        print(f"{piano:22}   n      bias    median      90th")
        for label, diff in differences():
            x = diff[use & np.isfinite(diff)]
            if x.size:
                median, tail = np.percentile(abs(x), [50, 90])
                print(f"{label:22} {x.size:3} {np.median(x):9.2f} {median:9.2f} {tail:9.2f}")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("recordings", type=Path)
    cli.add_argument("model", type=Path)
    args = cli.parse_args()
    with np.load(args.recordings) as library, np.load(args.model) as render:
        compare(library, render)

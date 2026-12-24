# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Play the recorded keys at the dynamics known to each instrument's fitter.

Each process compares one instrument. Import its map reader for the octave,
layer and playing conventions. No general SFZ parser is involved.
"""

from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path
import sys


FAMILIES = ("linden", "firefly", "strata", "cairn", "canopy", "aurora", "zephyr", "flint",
            "dew", "grove", "rime")


@dataclass
class Trial:
    group: str
    key: int
    velocity: float
    file: Path
    params: dict
    offset: int = 0
    tune: int = 0
    hold: float | None = None


def trials(root, name):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / name / "fit"))
    orchestra = root / "VSCO-2-CE-1.1.0"
    if name in ("dew", "grove"):
        from vsco import regions
        stops = {
            "OrganQuiet": {},
            "OrganLoud": dict(gedackt=0, principal=100, octave=100, nazard=100, fifteenth=100,
                              mixture=100, trumpet=100, bassoon=100),
            "OrganQuietPedal": dict(route="pedal", balance=0),
            "OrganLoudPedal": dict(route="pedal", balance=0, bourdon=0, flute=0, subbass=100,
                                   diapason=100, choral=100, posaune=100, clarion=100, bombarde=100),
        }
        for bank, params in ({"Harp": {}} if name == "dew" else stops).items():
            for key, path in regions(orchestra, bank):
                yield Trial(bank.lower(), key, .79, path, params)
        return
    import measure as fit

    if name == "linden":
        for t in fit.takes(root):
            yield Trial(t.piano, t.key, t.velocity, t.file, dict(piano=t.piano))
    elif name == "firefly":
        for t in fit.regions(root / "GregSullivan.E-Pianos-master"):
            # Several regions transpose the same source. Play the key of
            # the source, never a hand-off between two mapped keys.
            if t.low <= t.key <= t.high:
                yield Trial(t.kind, t.key, t.velocity / 127, t.file, dict(mechanism=t.kind),
                            t.offset, t.tune)
    elif name == "strata":
        for t in fit.takes(root / "RickenbackerBass/RickenbackerBass/SFZ"):
            if t.layer in fit.VELOCITY:
                style = "thumb" if t.layer.startswith("T") else "finger"
                yield Trial(style, t.key, fit.VELOCITY[t.layer], t.path, dict(stroke=style))
    elif name == "cairn":
        from listen import LAYERS
        folder = fit.collection(root / "salamander_drumkit_v1")
        for key, (part, names, _) in LAYERS.items():
            levels = names.split()
            for i, layer in enumerate(levels):
                for path in fit.takes(folder, part + "_" + layer):
                    yield Trial(part.lower(), key, (i + .5) / len(levels), path, {}, hold=.03)
    elif name == "canopy":
        from compare import settings
        for (part, stroke, layer, key), file in fit.library(orchestra):
            yield Trial(part + "-" + stroke, key, fit.DYNAMIC[layer], file, settings(part, stroke))
    elif name == "rime":
        for t in fit.takes(orchestra):
            yield Trial(t.group, 60, t.velocity, t.path, t.params, hold=t.hold)
    elif name == "flint":
        for t in fit.takes(orchestra):
            params, hold = dict(instrument=t.family), None if t.roll else .12
            if t.swell:
                params.update(stroke="swell", rise=1220, roll_rate=10.3)
                hold = 1.39
            elif t.roll and (t.family == "timpani" or t.key in (79, 81)):
                params["stroke"] = "roll"
            for file in t.files:
                yield Trial(t.group, t.key, t.velocity, file, params, hold=hold)
    elif name == "zephyr":
        for wind in fit.PROGRAMS:
            for stroke in fit.STROKES:
                for t in fit.takes(orchestra, wind, stroke):
                    yield Trial(wind + "-" + stroke, t.key, t.velocity, t.path, fit.settings(t))
    elif name == "aurora":
        for study in (False, True):
            sources = fit.sources(orchestra, None, study)
            layers = defaultdict(int)
            for n in sources:
                ident = n.instrument, n.playing, n.key
                layers[ident] = max(layers[ident], n.layer)
            for n, paths in sources.items():
                strength = fit.velocity(n, layers[n.instrument, n.playing, n.key])
                params, hold = fit.settings(n, study)
                group = ("second-" if study else "") + n.instrument + "-" + n.playing
                for path in paths:
                    yield Trial(group, n.key, strength, path, params, hold=hold if n.playing == "fall" else None)

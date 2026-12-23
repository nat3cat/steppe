# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Cirrus aims at a specified gain, even near Nyquist. Its graph and keyboard
edit the same parameters heard here. Only a connected key moves an external band."""


def check(t):
    def band(**changes):
        return {"band1." + key: value for key, value in {"enabled": True, **changes}.items()}

    def impulse(params, rate=48000):
        result = t.dsp(signals=["impulse"], sample_rate=rate, level_db=-24,
                       patch={"params": params})
        return {point["hz"]: point["db"] for point in result.sig["response_db"]}

    for rate, freq in [(22050, 8000), (44100, 16000), (48000, 16000), (96000, 125)]:
        curve = impulse(band(freq=freq, gain=11, q=2.5), rate)
        t.near(f"{freq} Hz at {rate}", curve[freq], 11, 0.03)
    for shape in ["low_cut", "high_cut"]:
        for slope in [6, 12, 18, 24, 36, 48, 72, 96]:
            curve = impulse(band(shape=shape, slope=f"db{slope}", freq=1000))
            t.near(f"{shape} {slope} dB/oct at the corner", curve[1000], -3.01, 0.02)
            t.near(f"{shape} {slope} dB/oct two octaves into the passband",
                   curve[4000 if shape == "low_cut" else 250], 0, 0.27)
            if slope >= 24:
                t.most(f"{shape} {slope} dB/oct stopband", curve[500 if shape == "low_cut" else 2000],
                       -slope + 0.1)

    curve = impulse({**band(freq=16000, gain=20, q=0.7), "band2.freq": 16000, "band2.gain": -20,
                     "band2.q": 0.7, "band2.enabled": True})
    t.most("inverse bells cancel across the spectrum", max(map(abs, curve.values())), 0.001)
    phase = impulse(band(shape="all_pass", freq=500, q=8))
    t.most("phase rotation leaves magnitudes intact", max(map(abs, phase.values())), 0.005)
    null = t.dsp(signals=["noise"], patch={"params": {"monitor": "difference", "output": 8}})
    t.silent("flat difference excludes output trim", null.read("peak"))

    external = band(dynamic=True, key="external", threshold=-30, attack=0.7, release=50,
                    range=-9, freq=1000, q=1.6)
    base = dict(patch={"params": external}, frequency_hz=1000, level_db=-18, signals=["sine"])
    t.near("disconnected external sidechain", t.dsp(**base).read("gain"), 0, 0.01)
    for hz, gain in [(1000, -9), (40, 0)]:
        keyed = t.dsp(**base, sidechain={"signal": "sine", "frequency_hz": hz, "level_db": -12})
        t.near(f"key at {hz} Hz", keyed.sig["sidechain"]["gain_change_db"], gain, 0.1)
    moving = t.dsp(signals=["sine"], frequency_hz=1000, level_db=-12,
                   patch={"params": {**external, "band1.key": "input", "band1.range": -24,
                                     "amount": 150}})
    t.near("movement meter includes Amount", moving.read("movement_1"), -36, 0.05)
    bypass = t.dsp(**{**base, "patch": {"params": {**external, "monitor": "bypass", "solo": 1,
                                                    "output": -20, "band1.gain": -20}}})
    t.near("bypass takes precedence over solo and trim", bypass.read("gain"), 0, 0.01)


def editor(t):
    def key(k, **mods):
        return {"action": "key", "key": k, **mods}

    def click(x, y, **mods):
        return {"action": "click", "x": x, "y": y, **mods}

    gestures = [click(341, 239), key("f"), key("1"), key("."), key("2"), key("5"), key("k"),
                key("Tab"), key("-"), key("2"), key("Tab"), key("3"), key("Enter"), key("d"),
                key("Right"), key("Up", shift=True), key("s"), key("Escape")]
    edits = t.preview(gestures)
    t.near("kilohertz entry then one semitone", edits["band1.freq"], 1250 * 2 ** (1 / 12), 0.001)
    t.near("fine gain nudge", edits["band1.gain"], -1.9, 0.001)
    t.near("tab to width", edits["band1.q"], 3.0, 0.001)
    t.ok("enable dynamics", edits["band1.dynamic"])
    t.near("escape leaves solo", edits.get("solo", 0), 0, 0)
    group = t.preview([click(300, 239), click(600, 239), key("a", ctrl=True), key("Up"),
                       key("b"), key("Tab"), key("s")])
    for i in (1, 2):
        t.near(f"group gain {i}", group[f"band{i}.gain"], 0.5, 0.001)
        t.ok(f"group bypass {i}", group[f"band{i}.bypass"])
    t.near("Tab wraps by frequency", group["solo"], 1, 0)
    cut = t.preview([click(330, 239, alt=True, shift=True),
                     {"action": "wheel", "x": 330, "y": 239, "steps": 1},
                     key("q"), key("9"), key("Enter")])
    t.ok("cut gesture", cut["band1.shape"] == "low_cut", cut["band1.shape"])
    t.ok("slope wheel", cut["band1.slope"] == "db36", cut["band1.slope"])
    t.near("resonance cap", cut["band1.q"], 4, 0.0001)
    handle = t.preview([click(300, 239), key("d"),
                        {"action": "drag", "x": 300, "y": 324.5, "to_x": 313, "to_y": 353},
                        click(806.5, 505)])
    t.near("range handle adjusts depth", handle["band1.range"], -8, 0.001)
    t.near("detector meter sets threshold", handle["band1.threshold"], -45, 0.001)
    amount = t.preview([click(570, 20), key("7"), key("5"), key("Enter")])
    t.near("percent entry is in display units", amount["amount"], 75, 0.001)

# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Play identical strokes into the overhead reference and the built instrument."""

import argparse
import json
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

import numpy as np
from scipy.signal import welch
import soundfile as sf

from measure import (EDGES, RATE, arrivals, collection, compare, db, energy, median,
                     movement, numbers, read, show_arrivals, show_rings, show_wires, takes, wires)


# Each cut in the library is peak normalised, even a ghost. Set a common
# performance curve here. These are listening levels, independent of the
# instrument's gain calibration.
LAYERS = {
    24: ("hihatFootStomp", "MP", .21),
    25: ("snare", "Ghost", .125),
    26: ("hihatSemiOpen4", "P F", .22),
    27: ("snareOFF", "P F", .50),
    28: ("snare2", "Ghost", .125),
    29: ("snare2OFF", "P F", .50),
    30: ("ride2Bell", "F", .24),
    31: ("ride2Crash", "MP FF", .29),
    32: ("crash3", "FF", .31),
    33: ("china2", "FF", .28),
    34: ("bellchime", "F", .22),
    35: ("kick2", "P F FF", .53),
    36: ("kick", "P F FF", .54),
    37: ("snareStick", "F", .39),
    38: ("snare", "Ghost MP F FF", .59),
    40: ("snare2", "Ghost MP F FF", .58),
    41: ("loTom", "PP MP FF", .51),
    42: ("hihatClosed", "P F", .20),
    44: ("hihatFoot", "MP", .21),
    46: ("hihatOpen", "P F FF", .22),
    49: ("crash1", "P FF", .31),
    50: ("hiTom", "P F FF", .45),
    51: ("ride1", "MP FF", .29),
    52: ("china1", "FF", .32),
    53: ("ride1Bell", "F", .25),
    55: ("splash1", "P F", .23),
    56: ("cowbell", "P MP FF", .24),
    57: ("crash2", "P FF", .29),
    59: ("ride2", "PP MP FF", .30),
}


def take_name(key, velocity):
    piece, available, _ = LAYERS[key]
    layers = available.split()
    index = min(len(layers) - 1, int(len(layers) * velocity))
    return f"{piece}_{layers[index]}"


def pocket():
    """Two bars at 93, opening the hat into the second backbeat."""
    result = []
    step = 15 / 93
    for i in range(0, 32, 2):
        if i not in (22, 28, 30):
            key = {10: 26, 14: 46, 16: 44}.get(i, 42)
            result.append((max(0, i * step + (.007 if i % 4 else -.002)), key,
                           [.81, .50, .76, .60, .73, .55, .86, .69][(i // 2) % 8]))
    for i, velocity in zip((0, 3, 6, 8, 11, 14, 16, 19, 20, 23, 26, 30),
                           (.93, .55, .74, .87, .66, .68, .96, .56, .72, .85, .76, .62)):
        result.append((i * step, 36, velocity))
    for i in (4, 12, 20, 28):
        result.append((i * step + .012, 38, .90 if i != 28 else .96))
    result += [(step * i + .008, 38, v) for i, v in [(7, .24), (9, .27), (15, .22), (18, .3), (25, .38)]]
    result += [(step * n, k, v) for n, k, v in [(22, 26, .66), (27, 50, .70), (29, 50, .81),
                                               (30, 41, .76), (31, 41, .9), (32, 49, .83), (32, 36, .95)]]
    return sorted(result)


def canter():
    """Three bars of swung eighths and a triplet pickup, then a caught crash."""
    eighth = 60 / 143 / 3
    result = []
    for i in range(12):
        ride = 51 if i < 4 else 59
        bell = 53 if i < 4 else 30
        time = eighth * i * 3
        if i < 10:
            result.append((time, bell if i in (2, 8) else ride, .66 + .115 * (i % 3)))
            if i % 2:
                result.append((time + eighth * 2.02, ride, .43))
        if i % 2:
            result.append((time, 44, .74))
            result.append((time + .008, 40, .83 if i != 9 else .96))
        else:
            result.append((time, 35, .78))
        if i in (0, 2, 4, 7, 8):
            result.append((time + 1.98 * eighth, 40, .29))
    result += [(i * eighth, k, v) for i, k, v in [(7, 37, .42), (12, 55, .55), (15, 28, .66),
               (23, 35, .62), (29, 28, .78), (30, 40, .71), (31, 40, .56), (32, 50, .88),
               (33, 50, .65), (34, 41, .90), (35, 41, .63), (36, 35, .96), (36, 57, .88),
               (39, 22, 1.)]]
    return sorted(result)


def stick(bow, bell):
    """Move between bow and bell without waiting for the old sound to stop."""
    values = (.72, .32, .48, .78, .57, .63, .55, .49, .72, .27, .34, .92, .81)
    return [(i * .227 + (.031 if i % 2 else .002), bell if i in (1, 6, 16, 19) else bow, v)
            for i, v in enumerate(values * 2)]


def footwork():
    result = []
    for i in range(32):
        key = 42 if i < 14 else 26
        if i in (13, 15, 25, 30):
            key = 46
        if i in (14, 16, 26, 31):
            key = 44
        result.append((i * .173, key, (.91, .28, .64, .32, .76, .24, .55, .6)[i % 8]))
    return result


def openings():
    """Lift from closed through all seven recorded apertures, twice."""
    pedal = (0., 12.5, 25., 37.5, 48., 62.5, 75., 87.5, 100.)
    steps = [(0.45 * i, 26, .32 if i < 9 else .86) for i in range(18)]
    moves = [dict(param="pedal", value=pedal[i % 9], at_s=t - .001)
             for i, (t, _, _) in enumerate(steps) if i]
    return steps, moves


def hands(skin, ghost):
    """Backbeats, a flam, low single strokes and a roll leading into a cross-stick."""
    steps = [(.58, skin, v) for v in (.25, .42, .63, .84, .99)]
    steps += [(.4, ghost, .86), (.18, skin, .67), (.039, ghost, .4), (.32, skin, .97),
              (.15, ghost, .78), (.088, ghost, .62), (.096, ghost, .58),
              (.113, skin, .28), (.15, skin, .33), (.08, skin, .36),
              (.17, skin, .84), (.18, 37, .58), (.43, skin, .92), (.57, 37, .81)]
    time, result = 0., []
    for delta, key, intensity in steps:
        result.append((time, key, intensity))
        time += delta
    return result


def grips():
    """Let a hand catch the dark ride, two crashes and the turned lips."""
    events = []
    for i, (rim, hand) in enumerate(((31, 21), (49, 22), (57, 22), (52, 23), (33, 23))):
        events.extend([(1.61 * i, rim, .94), (1.61 * i + .083, hand, .58)])
    return events


def overheads(folder, strokes, seconds, held=False, lifting=False):
    """Rotate takes per layer. End open hats when a closing foot reaches them."""
    n = int(seconds * RATE)
    wet = np.zeros((n, 2))
    positions = {}
    for ix, (time, key, velocity) in enumerate(strokes):
        if key < 24:
            continue
        name = take_name(key, velocity)
        if held:
            name = LAYERS[key][0] + "Choke_F"
        if lifting:
            stage = ix % 9
            if stage in (0, 8):
                key = 42 if stage == 0 else 46
                name = take_name(key, velocity)
            else:
                name = f"hihatSemiOpen{stage}_{'P' if velocity < .5 else 'F'}"
        pool = takes(folder, name)
        pick = positions.get(name, 0)
        positions[name] = (pick + 1) % len(pool)
        start = round(time * RATE)
        wave = read(pool[pick])[:n - start] * LAYERS[key][2] * velocity ** 1.32
        for j, (t, k, _) in enumerate(strokes[ix + 1:], ix + 1):
            pedal = key in (24, 26, 46) and (k in (42, 44) or (lifting and j % 9 == 0))
            hand = key in (32, 34, 49, 55, 57) and k == 22
            if not held and (pedal or hand):
                cutoff = round((t - time) * RATE)
                tail = np.arange(len(wave[cutoff:])) / RATE
                wave[cutoff:] *= np.exp(-tail[:, None] / .012)
                break
        wet[start:start + len(wave)] += wave
    return wet


def render(args, folder, strokes, seconds, settings=None, moves=None):
    """Use the released audio interface, with a throwaway host home."""
    env = dict(os.environ)
    for key in ("CLAP_PATH", "VST3_PATH"):
        env.pop(key, None)
    for key in ("HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA", "XDG_CONFIG_HOME", "XDG_DATA_HOME",
                "XDG_CACHE_HOME"):
        env[key] = str(folder.resolve())
    notes = [dict(key=k, velocity=v, start_s=t, length_s=.03) for t, k, v in strokes]
    options = dict(plugin=str(args.plugin.resolve()), signals=["notes"], notes=notes, seconds=seconds,
                   sample_rate=RATE, save=True, patch={"params": settings or {}})
    if moves:
        options["automation"] = moves
    job = json.dumps(dict(command="dsp.test", args=options))
    reply = subprocess.run([str(args.sandbox), "exec", job, "--workdir", str(folder / "session")],
                           capture_output=True, text=True, env=env, encoding="utf-8")
    if reply.returncode != 0:
        raise RuntimeError(reply.stderr + reply.stdout)
    report = json.loads(reply.stdout)
    for problem in report["problems"]:
        if not problem.startswith("still sounding"):
            raise RuntimeError(problem)
    wave, rate = sf.read(report["signals"][0]["path"], always_2d=True)
    if rate != RATE or len(wave) < round(seconds * rate):
        raise RuntimeError("Unexpected rate or length in host output")
    x = wave[:round(seconds * rate)]
    if x.shape[1] != 2 or not np.isfinite(x).all() or energy(x) <= 0.:
        raise RuntimeError("Expected an audible stereo render")
    return x


def print_pair(name, reference, model):
    print(f"{name:18s}  peaks {db(abs(reference).max()):5.1f} / {db(abs(model).max()):5.1f}"
          f"   RMS {db(energy(reference)):5.1f} / {db(energy(model)):5.1f}")


def spectrum(x):
    f, power = welch(x, RATE, nperseg=4096, axis=0)
    totals = np.histogram(f, EDGES, weights=power.mean(axis=1))[0] * f[1]
    return db(np.sqrt(totals))


def save_pair(folder, name, reference, model):
    sf.write(folder / f"{name}-reference.wav", reference, RATE, subtype="FLOAT")
    sf.write(folder / f"{name}-cairn.wav", model, RATE, subtype="FLOAT")
    a = reference / energy(reference)
    b = model / energy(model)
    # A three-second listening excerpt can end in a long ride decay.
    # Taper only the audition copy. Keep the measured takes intact.
    fade = np.linspace(1., 0., round(.03 * RATE))[:, None]
    a[-len(fade):] *= fade
    b[-len(fade):] *= fade
    both = np.concatenate([a, np.zeros((RATE // 2, 2)), b])
    sf.write(folder / f"{name}-ab.wav", both * (.90 / abs(both).max()), RATE, subtype="PCM_24")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kit", type=Path, help="folder with REAMDE and OH")
    parser.add_argument("--sandbox", type=Path, required=True)
    parser.add_argument("--plugin", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True, help="private scratch directory for comparisons")
    keys = parser.add_mutually_exclusive_group()
    keys.add_argument("--keys", type=int, nargs="+", choices=sorted(LAYERS))
    keys.add_argument("--all-keys", action="store_true", help="all techniques with matching takes")
    parser.add_argument("--velocities", type=float, nargs="+", default=[.28, .68, .95])
    parser.add_argument("--phrases", action="store_true", help="also render two short performances")
    parser.add_argument("--studies", action="store_true", help="ride, pedal, grip and snare exercises")
    args = parser.parse_args()
    if args.all_keys:
        args.keys = sorted(LAYERS)
    if not (args.phrases or args.studies or args.keys):
        parser.error("select --phrases, --studies or --keys")
    if any(not 0 < v <= 1 for v in args.velocities):
        parser.error("velocities must be in (0, 1]")
    if len({round(v * 127) for v in args.velocities}) != len(args.velocities):
        parser.error("choose velocities that give distinct MIDI velocity labels")
    kit = collection(args.kit)
    args.work = args.work.resolve()
    args.work.mkdir(exist_ok=True, parents=True)
    print("Reference / Cairn in dBFS. The reference uses a separate performance curve.")
    print("Band edges in Hz", EDGES)
    phrases = []
    changes = None
    if args.phrases:
        phrases += [("pocket", pocket()), ("canter", canter())]
    if args.studies:
        steps, changes = openings()
        phrases += [("bright", stick(51, 53)), ("dark", stick(59, 30) + [(6.39, 31, .94)]),
                    ("footwork", footwork()), ("openings", steps), ("shallow", hands(38, 25)),
                    ("deep", hands(40, 28)), ("grips", grips())]
    with TemporaryDirectory(dir=args.work) as d:
        host = Path(d)
        for name, strokes in phrases:
            lifting = name == "openings"
            a = overheads(kit, strokes, 8.4, held=name == "grips", lifting=lifting)
            b = render(args, host, strokes, 8.4, {"pedal": 0} if lifting else None,
                       changes if lifting else None)
            print_pair(name, a, b)
            print("   band delta dB", numbers(spectrum(b) - spectrum(a)))
            save_pair(args.work, name, a, b)
        for key in args.keys or []:
            for v in args.velocities:
                played = [(0., key, v)]
                strokes = takes(kit, take_name(key, v))
                name = f"k{key}-v{round(127 * v)}"
                a = overheads(kit, played, 3.)
                b = render(args, host, played, 3.)
                print_pair(name, a, b)
                compare(strokes, b)
                if key in (30, 31, 32, 33, 34, 49, 51, 52, 53, 55, 57, 59):
                    show_arrivals("reference", median([arrivals(read(path)) for path in strokes]))
                    show_arrivals("model    ", arrivals(b))
                if key in (25, 28, 38, 40):
                    snare = LAYERS[key][0]
                    show_wires("reference", median([wires(read(p), snare) for p in strokes]))
                    show_wires("model    ", wires(b, snare))
                if key in (24, 46):
                    show_rings("reference", [read(path) for path in strokes], key == 24)
                    show_rings("model    ", [b], key == 24)
                if key in (46, 49, 51, 59):
                    reference = median([movement(read(path)) for path in strokes])
                    print("   motion depth dB, from low flex to high wash")
                    print("     reference  ", numbers(reference[:, 0]))
                    print("     model      ", numbers(movement(b)[:, 0]))
                save_pair(args.work, name, a, b)


if __name__ == "__main__":
    main()

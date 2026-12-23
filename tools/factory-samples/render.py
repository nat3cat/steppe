#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Render 16-bit FLACs from stock instruments and effects through the sandbox's
MCP server, from synthetic percussion or from sequences of either. Usage:
  tools/factory-samples/render.py <recipes.json> [--out DIR] [--check]
      [--sandbox PATH] [--plugins DIR] [--plugin PATH] [--flac PATH]
Defaults: build/dev binaries, and the folder holding recipes.json. A file that
is already there is kept: factory samples are permanent, because projects play
them, so a changed sound needs a new name. --out renders all of them elsewhere,
to listen to. --check writes nothing and names the files this build would render
differently. Product changes may affect the sound. Keep the shipped copy.

recipes.json: {"schema": "supple.factory-samples/1.0", "rate": 48000,
"sounds": [...]}. A sound is a phrase through a chain:
  {"name": "keys", "chain": [{"product": "Sundog", "preset": "Twin suns"},
     {"product": "Cavern", "params": {"mix": 14}}],
   "notation": "1: C4:w", "tempo": 60, "tail_s": 1.0}
Each product comes from --plugins. A stage can load a named factory preset
and then change individual parameters. An older book gives a single "patch"
instead of a "chain" and plays it through --plugin (the Marram session reader).
For a self-contained percussion sound, give "seconds" and "percussion":
  {"name": "wood", "percussion": ["claves", 491, 0.06, 0.9, 20], "seconds": 0.42}
The five entries are the kind, pitch in Hz, lifetime in seconds, touch (0
to 1) and seed. A sequence places and sums earlier sounds:
  {"name": "break", "tempo": 100, "beats": 8,
   "hits": [["kick", 0, 0.0], ["hat", 0.5, -6.0]]}   (sound, beat, dB)
and takes, after it is made: "channels" (1 sums to mono, 2 keeps stereo),
"seconds" (what is kept from the start), "fade_ms" (a cosine fade at the
end), "fade_in_ms" (one at the start, so a hit begins at zero) and
"peak_db" (normalized to that peak). An "internal" sound is used by
sequences and not written.
"""
import percussion
import argparse, array, filecmp, json, math, os, re, shutil, struct, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tests/integration"))
from mcp_stdio import session  # noqa: E402

with open(os.path.join(ROOT, "cmake/Product.cmake"), encoding="utf-8") as product:
    PRODUCT_SLUG = re.search(r'set\(PRODUCT_SLUG\s+"([a-z0-9-]+)"\)', product.read())[1]
EXE = ".exe" if os.name == "nt" else ""


def read_wav(path):
    """Planar float channels and the rate of a PCM or float WAV."""
    data = open(path, "rb").read()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise RuntimeError(path + ": not a WAV")
    at, fmt, body = 12, None, None
    while at + 8 <= len(data):
        tag, size = data[at:at + 4], struct.unpack("<I", data[at + 4:at + 8])[0]
        chunk = data[at + 8:at + 8 + size]
        if tag == b"fmt ":
            fmt = chunk
        elif tag == b"data":
            body = chunk
        at += 8 + size + (size & 1)
    code, channels, rate = struct.unpack("<HHI", fmt[:8])
    bits = struct.unpack("<H", fmt[14:16])[0]
    if code == 0xFFFE:
        code = struct.unpack("<H", fmt[24:26])[0]
    width = bits // 8
    count = len(body) // width
    if code == 3 and bits == 32:
        values = array.array("f", body[:count * 4]).tolist()
    elif code == 3 and bits == 64:
        values = array.array("d", body[:count * 8]).tolist()
    elif code == 1 and bits in (16, 24, 32):
        scale = float(1 << (bits - 1))
        values = [int.from_bytes(body[i:i + width], "little", signed=True) / scale
                  for i in range(0, count * width, width)]
    else:
        raise RuntimeError(path + ": a WAV format this does not read")
    frames = len(values) // channels
    return [values[c:frames * channels:channels] for c in range(channels)], rate


def write_wav(path, channels, rate):
    """32-bit float."""
    frames = len(channels[0])
    interleaved = array.array("f", [channels[c][i] for i in range(frames) for c in range(len(channels))])
    body = interleaved.tobytes()
    head = b"RIFF" + struct.pack("<I", 36 + len(body)) + b"WAVEfmt " + \
        struct.pack("<IHHIIHH", 16, 3, len(channels), rate, rate * 4 * len(channels), 4 * len(channels), 32) + \
        b"data" + struct.pack("<I", len(body))
    with open(path, "wb") as f:
        f.write(head + body)


def finish(sound, channels, rate):
    """Its channel count, length, fade and peak, as the recipe says."""
    if sound.get("channels", 2) == 1 and len(channels) > 1:
        channels = [[sum(c[i] for c in channels) / len(channels) for i in range(len(channels[0]))]]
    elif len(channels) == 1 and sound.get("channels", 2) == 2:
        channels = [channels[0], list(channels[0])]
    if "seconds" in sound:
        keep = int(round(sound["seconds"] * rate))
        channels = [(c + [0.0] * max(0, keep - len(c)))[:keep] for c in channels]
    fade = int(round(sound.get("fade_ms", 0) * rate / 1000.0))
    fade_in = int(round(sound.get("fade_in_ms", 0) * rate / 1000.0))
    frames = len(channels[0])
    for c in channels:
        for k in range(min(fade, frames)):
            c[frames - 1 - k] *= 0.5 - 0.5 * math.cos(math.pi * k / fade)
        for k in range(min(fade_in, frames)):
            c[k] *= 0.5 - 0.5 * math.cos(math.pi * k / fade_in)
    if "peak_db" in sound:
        peak = max(abs(x) for c in channels for x in c)
        if peak > 0.0:
            gain = 10.0 ** (sound["peak_db"] / 20.0) / peak
            channels = [[x * gain for x in c] for c in channels]
    return channels


def render_note(mcp, sound, rate, args):
    ids = []
    if "chain" in sound:
        for item in sound["chain"]:
            name = item["product"]
            if not re.fullmatch(r"[A-Za-z][A-Za-z0-9 ]*", name):
                raise ValueError("expected a product name, got " + name)
            path = os.path.join(args.plugins, name + ".clap")
            instance = mcp.call("plugin_load", {"plugin": path})["instance"]
            ids.append(instance)
            if "preset" in item:
                mcp.call("preset_load", {"instance": instance, "source": "factory", "name": item["preset"]})
            if "params" in item:
                mcp.call("patch_merge", {"instance": instance, "patch": {"params": item["params"]}})
    else:
        instance = mcp.call("plugin_load", {"plugin": args.plugin})["instance"]
        ids.append(instance)
        mcp.call("patch_set", {"instance": instance, "patch": sound["patch"]})
    text = "notation 1\ntempo %g\n%s" % (sound.get("tempo", 60), sound["notation"])
    r = mcp.call("render", {"notation": text, "tail_s": sound.get("tail_s", 1.0), "name": sound["name"]})
    for instance in reversed(ids):
        mcp.call("plugin_remove", {"instance": instance})
    channels, got = read_wav(r["path"])
    if got != rate:
        raise RuntimeError("%s rendered at %d Hz, not %d" % (sound["name"], got, rate))
    latency = int(r.get("latency_samples", 0))  # the note starts at the file's first frame
    return [c[latency:] for c in channels]


def sequence(sound, made, rate):
    beat = 60.0 / sound["tempo"]
    frames = int(round(sound["beats"] * beat * rate))
    out = None
    for name, at, db in sound["hits"]:
        hit = made[name]
        if out is None:
            out = [[0.0] * frames for _ in hit]
        start, gain = int(round(at * beat * rate)), 10.0 ** (db / 20.0)
        for c in range(len(out)):
            src = hit[min(c, len(hit) - 1)]
            for i in range(min(len(src), frames - start)):
                out[c][start + i] += gain * src[i]
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("recipes")
    ap.add_argument("--out")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--sandbox", default=os.path.join(ROOT, "build/dev/host/sandbox", PRODUCT_SLUG + "-sandbox" + EXE))
    ap.add_argument("--plugins", type=os.path.abspath, default=os.path.join(ROOT, "build/dev/plugins/clap"))
    ap.add_argument("--plugin", type=os.path.abspath, default=os.path.join(ROOT, "build/dev/plugins/sessions/Marram.clap"))
    ap.add_argument("--flac", default=os.path.join(ROOT, "build/dev/tools/factory-samples/factory-sample-flac" + EXE))
    a = ap.parse_args()
    book = json.load(open(a.recipes, encoding="utf-8"))
    if book.get("schema") != "supple.factory-samples/1.0":
        sys.exit(a.recipes + ": not supple.factory-samples/1.0")
    rate = int(book.get("rate", 48000))
    folder = a.out or os.path.dirname(os.path.abspath(a.recipes))
    work = tempfile.mkdtemp(prefix="factory-samples-")
    out = os.path.join(work, "out") if a.check else folder
    os.makedirs(out, exist_ok=True)
    home = os.path.join(work, "home")
    os.makedirs(home)
    env = dict(os.environ, HOME=home, USERPROFILE=home, APPDATA=os.path.join(home, "config"),
               LOCALAPPDATA=os.path.join(home, "local"), XDG_DATA_HOME=os.path.join(home, "data"))
    # A private home: nothing of the user's settings or presets reaches the renders.
    server = [a.sandbox, "--mcp", "--workdir", os.path.join(work, "sandbox")]
    if any("chain" in s for s in book["sounds"]):
        server.extend(["--plugin-path", a.plugins])
    if any("patch" in s for s in book["sounds"]):
        server.extend(["--plugin-path", a.plugin])
    written, made = [], {}
    with session(server, "factory-samples", env=env) as mcp:
        mcp.call("session_set", {"sample_rate": rate})
        for sound in book["sounds"]:
            if "hits" in sound:
                raw = sequence(sound, made, rate)
            elif "percussion" in sound:
                raw = percussion.render(sound["percussion"], sound["seconds"], rate)
            else:
                raw = render_note(mcp, sound, rate, a)
            made[sound["name"]] = finish(sound, raw, rate)
            if sound.get("internal"):
                continue
            flac = os.path.join(out, sound["name"] + ".flac")
            if not a.out and os.path.exists(flac):
                continue
            wav = os.path.join(work, sound["name"] + ".wav")
            write_wav(wav, made[sound["name"]], rate)
            subprocess.run([a.flac, wav, flac], check=True)
            written.append(sound["name"] + ".flac")
            print("%-12s %6.2f s  %3d KB" % (sound["name"], len(made[sound["name"]][0]) / rate,
                                             os.path.getsize(flac) // 1024))
    differ = [n for n in written if a.check and not (os.path.exists(os.path.join(folder, n)) and
                                                    filecmp.cmp(os.path.join(out, n), os.path.join(folder, n), False))]
    shutil.rmtree(work, ignore_errors=True)
    for n in differ:
        print("differs from the file that ships:", n)
    return 1 if differ else 0


if __name__ == "__main__":
    sys.exit(main())

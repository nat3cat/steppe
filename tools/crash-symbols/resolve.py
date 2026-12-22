#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
"""Names the functions in the stack of a local crash report.

    resolve.py --symbols PATH [--symbols PATH ...] REPORT.json

PATH is an executable, a plug-in, a separate symbol file (.debug, .dSYM, .pdb beside its image)
or a folder that is searched for them. A module of the report is matched to a file by its build
id, so give it the files of the build that crashed. The names come from llvm-symbolizer, which
must be on the PATH (or in LLVM_SYMBOLIZER). Nothing is written or downloaded.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys


def elf_id(data):
    if data[4] != 2 or data[5] != 1:  # 64-bit, little endian
        return None
    offset, = struct.unpack_from("<Q", data, 32)
    size, count = struct.unpack_from("<HH", data, 54)
    for at in range(offset, offset + size * count, size):
        kind, _, start, _, _, length = struct.unpack_from("<IIQQQQ", data, at)
        note, end = start, start + length
        while kind == 4 and note + 12 <= end:  # PT_NOTE
            names, bytes_, what = struct.unpack_from("<III", data, note)
            body = note + 12 + (names + 3 & ~3)
            if what == 3 and data[note + 12:note + 15] == b"GNU":
                return data[body:body + bytes_].hex()
            note = body + (bytes_ + 3 & ~3)
    return None


def macho_ids(data):
    """The UUID of each architecture: a universal binary has more than one."""
    if data[:4] == b"\xca\xfe\xba\xbe":
        count, = struct.unpack_from(">I", data, 4)
        starts = [struct.unpack_from(">I", data, 8 + 20 * i + 8)[0] for i in range(count)]
    else:
        starts = [0]
    for start in starts:
        if data[start:start + 4] != b"\xcf\xfa\xed\xfe":
            continue
        commands, = struct.unpack_from("<I", data, start + 16)
        at = start + 32
        for _ in range(commands):
            kind, size = struct.unpack_from("<II", data, at)
            if kind == 0x1B:  # LC_UUID
                yield data[at + 8:at + 24].hex()
            at += size


def pe_id(data):
    pe, = struct.unpack_from("<I", data, 60)
    if data[pe:pe + 4] != b"PE\0\0":
        return None
    sections, optional = struct.unpack_from("<H12xH", data, pe + 6)
    directory, size = struct.unpack_from("<II", data, pe + 24 + 112 + 6 * 8)  # the debug one
    for at in range(pe + 24 + optional, pe + 24 + optional + 40 * sections, 40):
        length, address, _, raw = struct.unpack_from("<IIII", data, at + 8)
        if not address <= directory < address + length:
            continue
        first = directory - address + raw
        for entry in range(first, first + size, 28):
            kind, _, _, start = struct.unpack_from("<IIII", data, entry + 12)
            if kind == 2 and data[start:start + 4] == b"RSDS":  # CodeView: a GUID and an age
                one, two, three, rest, age = struct.unpack_from("<IHH8sI", data, start + 4)
                return f"{one:08x}{two:04x}{three:04x}{rest.hex()}{age:08x}"
    return None


def build_ids(path):
    try:
        with open(path, "rb") as file:
            magic = file.read(4)
            if magic[:4] == b"\x7fELF":
                return [elf_id(magic + file.read())]
            if magic in (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe"):
                return list(macho_ids(magic + file.read()))
            if magic[:2] == b"MZ":
                return [pe_id(magic + file.read())]
    except (OSError, struct.error, IndexError):
        pass
    return []


def find_images(roots, wanted):
    """Which file holds each of the `wanted` build ids: the one with debug information, where
    both an image and its symbol file are there."""
    found = {}
    for root in roots:
        files = [root] if root.is_file() else sorted(p for p in root.rglob("*") if p.is_file())
        for path in files:
            if path.is_symlink():
                continue
            for build in build_ids(path):
                symbols = path.suffix == ".debug" or ".dSYM" in str(path)
                if build in wanted and (build not in found or symbols):
                    found[build] = path
    return found


def symbolize(tool, path, form, frames):
    """The functions at each frame's address, innermost first where some were inlined."""
    # The address after a call can belong to the next line, or function: look inside the call.
    addresses = [int(f["offset"], 16) - (1 if f.get("return") else 0) for f in frames]
    command = [tool, "--output-style=JSON", "--obj=" + str(path)]
    if form == "pe":  # such an offset counts from where the image was loaded
        command.append("--relative-address")
    result = subprocess.run(command, input="".join(f"0x{a:x}\n" for a in addresses),
                            capture_output=True, text=True, check=True)
    answers = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
    return [answer.get("Symbol", []) for answer in answers]


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--symbols", action="append", type=Path, required=True,
                        help="a file or a folder to look for the build's binaries in")
    parser.add_argument("report", type=Path)
    options = parser.parse_args()
    tool = os.environ.get("LLVM_SYMBOLIZER") or shutil.which("llvm-symbolizer")
    if not tool:
        sys.exit("llvm-symbolizer was not found; install LLVM or set LLVM_SYMBOLIZER")
    report = json.loads(options.report.read_text(encoding="utf-8"))
    if report.get("schema") != "supple.crash-report/1.0":
        sys.exit(f"{options.report} is not a crash report")
    modules = report.get("modules", [])
    images = find_images(options.symbols, {m["id"] for m in modules if m.get("id")})
    print(f"{report['incident']}  {report['kind']}  {report['platform']}")
    for module in modules:
        print(f"  {module['id'] or 'no build id'}  {images.get(module['id'], 'not found')}")
    for thread in report.get("threads", []):
        frames = thread.get("frames", [])
        if not frames:
            continue
        print(f"\n{thread['role']}  {thread.get('registered', '')}  {thread.get('entry', '')}".rstrip())
        named = {}
        for index, module in enumerate(modules):
            mine = [i for i, f in enumerate(frames) if f.get("module") == index]
            if mine and module["id"] in images:
                symbols = symbolize(tool, images[module["id"]], module["format"],
                                    [frames[i] for i in mine])
                named.update(zip(mine, symbols))
        for i, frame in enumerate(frames):
            place = "in no file" if frame.get("module") is None else \
                f"module {frame['module']} +{frame['offset']}"
            symbols = [s for s in named.get(i, []) if s.get("FunctionName")]
            for symbol in symbols or [{}]:
                source = symbol.get("FileName")
                where = f"  {source}:{symbol['Line']}" if source else ""
                print(f"  #{i:<3} {symbol.get('FunctionName', '?')}  ({place}){where}")


if __name__ == "__main__":
    main()

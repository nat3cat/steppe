#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
"""No two types of the DAW have the same full name.

Two files may each define a `supple::engine::Pass`, and every compiler accepts it. The
linker then keeps one std::vector<supple::engine::Pass>::push_back for both, and one of them runs
on memory that it reads as the other. Which one, and whether that crashes, differs between
platforms. Nothing else that we run reports it.

It reads the headers and the sources of the libraries and the host, by the layout that
clang-format gives them. An unnamed namespace makes a name its file's own. Two definitions in one
file are a platform's each.

Usage: one_definition.py <repository>
"""

import collections
import pathlib
import re
import sys

FOLDERS = ["libs", "host", "daw"]  # (Plug-ins and stock modules are built apart from each other.)
SKIPPED = {"build", "third_party", "tests"}
IGNORED = re.compile(
    r'R"(\w*)\(.*?\)\1"|/\*.*?\*/|"(?:[^"\\\n]|\\.)*"|(?<!\w)\'(?:[^\'\\\n]|\\.)*\'|//[^\n]*', re.S
)
NAMESPACE = re.compile(r"\s*(?:inline\s+)?namespace\s*([\w:]*)\s*\{")
TYPE = re.compile(
    r"(?:template\s*<.*>\s*)?(?:struct|class|union|enum(?:\s+(?:class|struct))?)\s+"
    r"(?:alignas\([^)]*\)\s*)?(\w+)\s*(?:final\s*)?(?::[^:;][^;]*)?\{"
)


def types(text):
    """The full name of each type that `text` defines in a named namespace, and its line."""
    text = IGNORED.sub(lambda m: "\n" * m.group().count("\n"), text)
    within, depth = [], 0
    for number, line in enumerate(text.split("\n"), 1):
        if opened := NAMESPACE.match(line):
            within.append((depth, opened.group(1)))
        elif (found := TYPE.match(line)) and depth == len(within) and all(n for _, n in within):
            yield "::".join([name for _, name in within] + [found.group(1)]), number
        depth += line.count("{") - line.count("}")
        while within and depth <= within[-1][0]:
            within.pop()


def main():
    root = pathlib.Path(sys.argv[1])
    defined = collections.defaultdict(dict)
    for folder in FOLDERS:
        for path in sorted((root / folder).rglob("*")):
            place = path.relative_to(root)
            if path.suffix in {".h", ".cpp", ".mm"} and not SKIPPED & set(place.parts):
                for name, line in types(path.read_text(encoding="utf-8")):
                    defined[name].setdefault(place, line)
    if len(defined) < 1000:
        sys.exit("one_definition.py: it no longer finds the types")
    twice = {name: places for name, places in defined.items() if len(places) > 1}
    for name, places in twice.items():
        print(f"{name} is defined twice:", *(f"\n  {p}:{line}" for p, line in places.items()))
    sys.exit(1 if twice else 0)


main()

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
"""Fails when first-party documents or comments refer to something that is not there.

  * a relative link or an anchor in a Markdown file;
  * `file.md#anchor` and `docs/...` in code, and `file.md §n`;
  * a repository path in backticks in a Markdown file;
  * ADR-NNNN that is neither a record in docs/decisions/ nor in the table of retired
    numbers in its README, or a record the README does not list;
  * a command name in backticks that the registry (skill/generated/) does not know.

Run: tools/docs-check/check.py [--root <repo>]
"""
import argparse
import collections
import pathlib
import posixpath
import re
import subprocess
import sys

CODE = {".c", ".cpp", ".h", ".m", ".mm", ".py", ".cmake", ".sh", ".in", ".yml", ".yaml", ".nsi", ".json", ".lua",
        ".txt"}
SKIP = ("third_party/", "docs/demos/", "libs/command-bus/tests/golden/", "tests/fuzz/project-corpus/",
        "daw/gui/tests/golden/")
TOP = r"(?:ARCHITECTURE\.md|assets|cmake|daw|docs|host|libs|mcp|modules|plugins|skill|tests|tools|\.github)"
FENCE = re.compile(r"^(\s*)(`{3,}|~{3,}).*?^\s*\2\s*$", re.MULTILINE | re.DOTALL)
SPAN = re.compile(r"(`+)(.+?)\1", re.DOTALL)
LINK = re.compile(r"!?\[(?:[^\]\[]|\[[^\]]*\])*\]\(\s*<?([^)\s>]+)>?(?:\s+\"[^\"]*\")?\s*\)")
HEADING = re.compile(r"^#{1,6}\s+(.+?)\s*#*\s*$", re.MULTILINE)
ADR = re.compile(r"\bADR-?(\d{4})\b")
SECTION = re.compile(r"\b([a-z0-9][a-z0-9-]*\.md)`?\s+§(\d+(?:\.\d+)*[a-z]?)")
DOC_ANCHOR = re.compile(r"\b((?:[\w.-]+/)*[\w.-]+\.md)#([\w-]+)")
DOC_PATH = re.compile(r"\bdocs/[\w./-]+\.\w+")
REPO_PATH = re.compile(rf"^{TOP}(?:/[\w.@+-]+)*/?$")
DOTTED = re.compile(r"^[a-z][a-z0-9_]*(?:\.[a-z][a-z0-9_]*)+$")
MCP_METHODS = {"tools/list", "tools/call"}
# Documents and files of the plug-in framework, which name paths in the products made with it.
FRAMEWORK = ("plugins/template/", "plugins/suite/export/")
# The music decisions still name files and commands of their time.
UNCHECKED = tuple(f"docs/decisions/{number:04d}-" for number in range(121, 158))


def blank(match):
    return re.sub(r"[^\n]", " ", match.group(0))


def slug(heading):
    """GitHub's anchor for a heading."""
    text = re.sub(r"!?\[([^\]]*)\]\([^)]*\)", r"\1", heading)
    text = re.sub(r"[`*]", "", text).strip().lower()
    return re.sub(r"[^\w\- ]", "", text).replace(" ", "-")


class Tree:
    def __init__(self, root):
        self.root = root
        listing = subprocess.run(["git", "-C", str(root), "ls-files", "-z", "--cached", "--others",
                                  "--exclude-standard"], capture_output=True, check=True).stdout.decode()
        self.files = [f for f in listing.split("\0") if f and not f.startswith(SKIP) and (root / f).is_file()]
        self.text = {f: (root / f).read_text(encoding="utf-8", errors="replace") for f in self.files
                     if pathlib.PurePosixPath(f).suffix in CODE | {".md"}}
        self.docs = [f for f in self.text if f.endswith(".md")]
        self.by_name = collections.defaultdict(list)
        for doc in self.docs:
            self.by_name[doc.rsplit("/", 1)[-1]].append(doc)
        self.anchor_cache = {}

    def exists(self, path):
        return (self.root / path).exists()

    def anchors(self, doc):
        if doc not in self.anchor_cache:
            text = FENCE.sub(blank, self.text[doc]) if doc in self.text else ""
            seen, found = collections.Counter(), set(re.findall(r"<a (?:id|name)=\"([^\"]+)\"", text))
            for heading in HEADING.findall(text):
                name = slug(heading)
                found.add(name if not seen[name] else f"{name}-{seen[name]}")
                seen[name] += 1
            self.anchor_cache[doc] = found
        return self.anchor_cache[doc]

    def numbered(self, doc):
        return {m.group(1) for m in re.finditer(r"^#{1,6}\s+§?(\d+(?:\.\d+)*[a-z]?)[. :]", self.text[doc], re.MULTILINE)}


def line_of(text, position):
    return text.count("\n", 0, position) + 1


def check_links(tree, errors):
    for doc in tree.docs:
        text = tree.text[doc]
        prose = SPAN.sub(blank, FENCE.sub(blank, text))
        for match in LINK.finditer(prose):
            target = match.group(1)
            if re.match(r"[a-z][a-z0-9+.-]*:", target):
                continue
            path, _, anchor = target.partition("#")
            where = f"{doc}:{line_of(text, match.start())}"
            linked = posixpath.normpath(posixpath.join(posixpath.dirname(doc), path)) if path else doc
            if not tree.exists(linked):
                errors.append(f"{where}: link to {target}, which does not exist")
            elif anchor and linked in tree.text and anchor not in tree.anchors(linked):
                errors.append(f"{where}: {linked} has no heading for #{anchor}")


def check_paths(tree, errors):
    for doc in tree.docs:
        if doc.startswith((*FRAMEWORK, *UNCHECKED)):
            continue
        text = tree.text[doc]
        for match in SPAN.finditer(FENCE.sub(blank, text)):
            path = match.group(2).split(":")[0].split("#")[0]
            if (REPO_PATH.match(path) and ("/" in path or path.endswith(".md")) and path not in MCP_METHODS
                    and not tree.exists(path) and not tree.exists(f"{doc.rpartition('/')[0]}/{path}")):
                errors.append(f"{doc}:{line_of(text, match.start())}: `{path}` does not exist")


def check_code_references(tree, errors):
    for name, text in tree.text.items():
        if name.startswith(("tools/docs-check/", *UNCHECKED)):
            continue
        for match in DOC_ANCHOR.finditer(text):
            targets = tree.by_name.get(match.group(1).rsplit("/", 1)[-1], [])
            if targets and not name.endswith(".md") and not any(match.group(2) in tree.anchors(t) for t in targets):
                errors.append(f"{name}:{line_of(text, match.start())}: no heading for {match.group(0)}")
        for match in SECTION.finditer(text):
            targets = [t for t in tree.by_name.get(match.group(1), []) if tree.numbered(t)]
            if not any(match.group(2) in tree.numbered(t) for t in targets):
                errors.append(f"{name}:{line_of(text, match.start())}: {match.group(1)} has no §{match.group(2)}")
        if not name.endswith(".md") and not name.startswith(FRAMEWORK):
            for match in DOC_PATH.finditer(text):
                if not tree.exists(match.group(0)):
                    errors.append(f"{name}:{line_of(text, match.start())}: {match.group(0)} does not exist")


def check_decisions(tree, errors):
    index = "docs/decisions/README.md"
    if index not in tree.text:
        return
    listing, _, retired_text = tree.text[index].partition("\n## Retired numbers")
    records = {m.group(1): f for f in tree.files if (m := re.fullmatch(r"docs/decisions/(\d{4})-[\w-]+\.md", f))}
    retired = {number for row in re.findall(r"^\|([\d, ]+)\|", retired_text, re.MULTILINE)
               for number in re.findall(r"\d{4}", row)}
    for number, record in sorted(records.items()):
        if f"({record.rsplit('/', 1)[-1]})" not in listing:
            errors.append(f"{index}: does not list {record}")
        if number in retired:
            errors.append(f"{index}: {number} is retired but {record} exists")
    for name, text in tree.text.items():
        if name.startswith("tools/docs-check/"):
            continue
        for match in ADR.finditer(text):
            if match.group(1) not in records and match.group(1) not in retired:
                errors.append(f"{name}:{line_of(text, match.start())}: ADR-{match.group(1)} is neither a record nor "
                              f"listed under Retired numbers in {index}")


def check_commands(tree, errors):
    commands = set()
    for name, text in tree.text.items():
        if re.match(r"skill/generated/(engine|sandbox)/", name):
            commands.update(c for c in re.findall(r"^## `([a-z_.]+)@\d+`", text, re.MULTILINE) if "." in c)
    groups = {c.split(".")[0] for c in commands}
    verbs = {c.split(".")[-1] for c in commands}
    in_code = set()
    for name, text in tree.text.items():
        if not name.endswith(".md"):
            in_code.update(re.findall(r"[a-z][a-z0-9_]*(?:\.[a-z][a-z0-9_]*)*", text))
    for doc in tree.docs:
        if doc.startswith(("skill/generated/", *FRAMEWORK, *UNCHECKED)):
            continue
        text = tree.text[doc]
        for match in SPAN.finditer(FENCE.sub(blank, text)):
            name = match.group(2)
            if not DOTTED.match(name) or name.split(".")[0] not in groups or name in in_code:
                continue
            # What is left is a wrong command, or a member of an object (`project.console9`)
            # or of a command's result (`engine.status.recording`).
            last = name.split(".")[-1]
            if ".".join(name.split(".")[:2]) not in commands and (last in verbs or last not in in_code):
                errors.append(f"{doc}:{line_of(text, match.start())}: `{name}` is not a command")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--root", type=pathlib.Path, default=pathlib.Path(__file__).resolve().parents[2])
    tree = Tree(parser.parse_args(argv).root.resolve())
    errors = []
    for check in (check_links, check_paths, check_code_references, check_decisions, check_commands):
        check(tree, errors)
    for error in sorted(set(errors)):
        print(error, file=sys.stderr)
    print(f"docs-check: {len(set(errors))} problems" if errors else f"docs-check: OK ({len(tree.docs)} documents)")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())

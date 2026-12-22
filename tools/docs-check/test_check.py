#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
import contextlib
import io
import pathlib
import subprocess
import tempfile
import unittest

import check

INDEX = "| [0003](0003-toolchain.md) | Toolchain |\n\n## Retired numbers\n\n| ADR | Now in |\n|---|---|\n| 0001, 0002 | here |\n"
SPEC = "# Spec: mixer\n\n## 1. Strips\n\n### 1.2 Pan law\n\n## Same\n\n## Same\n"
REFERENCE = "## `track.add@1`\n\n## `track.set@1`\n"


class DocsCheck(unittest.TestCase):
    def problems(self, **files):
        """What the check reports about a small sound tree plus `files` (`__` is `/`)."""
        tree = {
            "README.md": "# Product\n\n[mixer](docs/specs/mixer.md#12-pan-law) and `docs/specs/mixer.md`\n",
            "docs/specs/mixer.md": SPEC,
            "docs/decisions/README.md": INDEX,
            "docs/decisions/0003-toolchain.md": "# Toolchain\n",
            "skill/generated/engine/track.md": REFERENCE,
            "host/mixer.cpp": "// docs/specs/mixer.md#1-strips, mixer.md §1.2, ADR-0001 and ADR-0002\n",
            **files,
        }
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder)
            subprocess.run(["git", "init", "-q", folder], check=True)
            for name, text in tree.items():
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_text(text, encoding="utf-8")
            errors = io.StringIO()
            with contextlib.redirect_stderr(errors), contextlib.redirect_stdout(io.StringIO()):
                status = check.main(["--root", folder])
        lines = errors.getvalue().splitlines()
        self.assertEqual(status, 1 if lines else 0)
        return lines

    def assert_problem(self, expected, **files):
        lines = self.problems(**files)
        self.assertEqual(len(lines), 1, lines)
        self.assertIn(expected, lines[0])

    def test_a_sound_tree_passes(self):
        self.assertEqual(self.problems(), [])

    def test_links(self):
        self.assert_problem("a.md:3: link to gone.md", **{"a.md": "# A\n\n[x](gone.md)\n"})
        self.assert_problem("no heading for #pan", **{"a.md": "[x](docs/specs/mixer.md#pan)\n"})
        self.assertEqual(self.problems(**{"a.md": "[x](docs/specs/mixer.md#same-1) [y](https://example.org/z)\n"}), [])
        self.assertEqual(self.problems(**{"a.md": "```\n[x](gone.md)\n```\n`[y](gone.md)`\n"}), [])

    def test_repository_paths(self):
        self.assert_problem("`host/gone.cpp` does not exist", **{"a.md": "See `host/gone.cpp`.\n"})
        self.assertEqual(self.problems(**{"a.md": "`host/mixer.cpp:1`, `host/<name>.cpp`, `build/dev/x`\n"}), [])

    def test_references_from_code(self):
        self.assert_problem("no heading for docs/specs/mixer.md#pan", **{"host/a.h": "// docs/specs/mixer.md#pan\n"})
        self.assert_problem("mixer.md has no §7", **{"host/a.h": "// mixer.md §7\n"})
        self.assert_problem("docs/specs/gone.md does not exist", **{"host/a.h": "// docs/specs/gone.md\n"})

    def test_decisions(self):
        self.assert_problem("ADR-0042 is neither", **{"host/a.h": "// ADR-0042\n"})
        self.assert_problem("does not list docs/decisions/0004-audio.md", **{"docs/decisions/0004-audio.md": "# A\n"})
        self.assertIn("0001 is retired but docs/decisions/0001-name.md exists",
                      "\n".join(self.problems(**{"docs/decisions/0001-name.md": "# Name\n"})))

    def test_commands(self):
        self.assert_problem("`track.gone.set` is not a command", **{"a.md": "`track.gone.set` and `track.add`\n"})
        self.assertEqual(self.problems(**{"a.md": "`track.set`, `other.thing`, `track.colour`\n",
                                          "host/b.cpp": "int colour;\n"}), [])


if __name__ == "__main__":
    unittest.main()

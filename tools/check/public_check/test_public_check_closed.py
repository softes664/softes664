# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the rule closed-reference of public_check.py (public_check_closed.py).

Run by `make test-tools` (unittest discover in this folder); fixture tree and runner in
test_public_check_base.py. The first class uses the synthetic pattern of the fixture tree, the
others the real tools/config/closed-references.txt: every kind of reference is found in every kind
of source file, and what a public file may name passes. The planted references are built from parts,
so that this file holds none of them.
"""

from __future__ import annotations

import re
import unittest
from typing import Final

from public_check_closed import CLOSED_REFERENCES
from test_public_check_base import (
    DEFAULT_LIST,
    EXIT_FAILED,
    REAL_ROOT,
    REFERENCE_HIT,
    REFERENCE_RULE,
    SPDX,
    SPDX_HASH,
    TreeCase,
)

# A source file of each kind: its header, the start and the end of a comment line.
SOURCE_KINDS: Final = {
    "src/a.c": (SPDX, "/* ", " */"),
    "src/start.S": (SPDX, "@ ", ""),
    "src/link.ld": (SPDX, "/* ", " */"),
    "src/Makefile": (SPDX_HASH, "# ", ""),
    "src/tool.py": (SPDX_HASH, "# ", ""),
    "src/run.sh": ("#!/bin/sh\n" + SPDX_HASH, "# ", ""),
}

# One text or more of each kind of reference, in parts.
CLOSED_TEXTS: Final = (
    "see AN" + "-007 section 9",
    "network binding (ADR" + "-0006)",
    "(PR" + "-017) the read after the barrier",
    "case of VP" + "-ENET-TX section 3",
    "TVP" + "-TRACE",
    "RST" + "-001",
    "SCS" + "-001",
    "CS" + "-21: a reason",
    "SPS" + "-001",
    "PY" + "-10: an offset",
    "RQS" + "-001 section 5",
    "DEV" + "-001 applies",
    "Software Code" + " Standard",
    "the T" + "-5 pair",
    "enet_tx BT" + "-9",
    "main finding S6" + "-7",
    "record" + " 5.14",
    "softes664" + "-ce" + "rt bench notes",
    "the ce" + "rt repository",
    "values of bench" + "/uboot-factory.md",
    "requirements" + "/llr-tx" + ".sdoc",
    "llr-tx" + ".sdoc",
    "limit (own" + "er 2026)",
    "Own" + "er decision",
    "found by the code" + " review",
    "review" + " round 2",
    "decision" + " D4",
    "until the RX" + " plan",
    "plan" + " Ta" + "sk 7",
    "docs/plans" + "/20261210-tx-core.md",
    "Task" + " 7",
    "not before M" + "2",
    "mile" + "stone",
    "open" + " question 5",
    "project" + " order A3a",
    "measured" + " 2026-12",
    "part 2" + " review",
)

# What a public file may name, and words close to a pattern.
ALLOWED_TEXTS: Final = (
    "Implements: LLR-BSP-123, HLR-TX-016, TOR-TXC-012",
    "LLR-CFG-020.1",
    "ARINC 664 P7 3.2.6.1, ARINC 653 2.3.5.6",
    "RFC 791, RFC 5737",
    "MISRA C:2012 rule 8.7",
    "i.MX6DQ RM, GPT chapter; IMX6DQCE ERR005199",
    "Exception (constant): an address of the reference manual",
    "/* #lizard forgives: a table of values */",
    "the copyright owner",
    "the owners of a buffer",
    "the docs/plans/ folder",
    "a certain result, a certificate",
    "a recorded frame, the last record",
    "UTF-8, X-ray, CRC-32",
)


def reference_lines(output: str, path: str) -> set[int]:
    """Return the numbers of the lines of *path* that *output* reports with the rule."""
    form = re.compile(re.escape(path) + r":(\d+) closed-reference \(")
    return {int(match.group(1)) for match in map(form.match, output.splitlines()) if match}


class Rule(TreeCase):
    """The rule on the synthetic pattern: what it scans and what is exempt."""

    def test_found(self) -> None:
        """Find a reference in a line, named by the line of its pattern, with and without .git."""
        for git in (True, False):
            with self.subTest(git=git):
                self.setUp()
                self.make_tree(files={"src/a.c": SPDX + f"/* {REFERENCE_HIT} */\n"}, git=git)
                output = self.assert_finding(f"src/a.c:4 {REFERENCE_RULE}")
                self.assertIn("1 findings", output)

    def test_case_sensitive(self) -> None:
        """Match the case of the pattern only."""
        self.make_tree(files={"src/a.c": SPDX + f"/* {REFERENCE_HIT.lower()} */\n"})
        self.assert_passes()

    def test_pattern_file_exempt_from_this_rule_only(self) -> None:
        """Skip the pattern file, and only it; the other rules still scan it."""
        text = "# closed references\nZqref-[0-9]+\n"
        self.make_tree(files={CLOSED_REFERENCES: text + f"# {REFERENCE_HIT}\n"})
        self.assert_passes()
        self.setUp()
        planted = "zqclosed-" + "abc"
        self.make_tree(files={CLOSED_REFERENCES: text + planted + "\n"})
        self.assert_finding(f"{CLOSED_REFERENCES}:3 closed-pattern (closed.txt:2)")
        self.setUp()
        self.make_tree(files={"tools/config/other.txt": REFERENCE_HIT + "\n"})
        self.assert_finding(f"tools/config/other.txt:1 {REFERENCE_RULE}")

    def test_unity_and_binary_not_scanned(self) -> None:
        """Skip the copied Unity sources and a binary file; a file not UTF-8 has its own rule."""
        unity = f"/* Unity\n   SPDX-License-Identifier: MIT\n   {REFERENCE_HIT} */\n"
        blob = b"\x00" + REFERENCE_HIT.encode() + b"\n"
        self.make_tree(files={"tests/unity/unity.c": unity, "src/blob.bin": blob})
        self.assert_passes()
        self.setUp()
        self.make_tree(files={"src/x.txt": b"\xff" + REFERENCE_HIT.encode() + b"\n"})
        output = self.assert_finding("src/x.txt NOT-UTF8")
        self.assertIn("1 findings", output)

    def test_bad_pattern_refused(self) -> None:
        """Refuse a pattern that does not compile."""
        self.make_tree(files={CLOSED_REFERENCES: "# closed references\nzq(\n"})
        self.assert_refused(f"{CLOSED_REFERENCES}:2: the pattern does not compile")

    def test_file_without_a_pattern_refused(self) -> None:
        """Refuse an empty pattern file or one of comments only: the rule would find nothing."""
        for name in (CLOSED_REFERENCES, "tools/config/leak-patterns.txt"):
            for text in ("", "# a comment\n\n"):
                with self.subTest(name=name, text=text):
                    self.setUp()
                    self.make_tree(files={name: text})
                    self.assert_refused(f"{name}: no pattern in it")

    def test_link_target_not_scanned(self) -> None:
        """Skip the target of a symbolic link: it is no text of the public copy."""
        self.make_tree(listed=(*DEFAULT_LIST, "link"), git=False)
        (self.root / "link").symlink_to(REFERENCE_HIT)
        self.stage_all()
        self.assert_passes()


class RealPatterns(TreeCase):
    """The pattern file of this repository."""

    def real_tree(self, texts: tuple[str, ...]) -> dict[str, int]:
        """Build a tree with each of *texts* in a comment line of a file of each kind.

        Return the number of the first of these lines per file.
        """
        files: dict[str, str | bytes | None] = {
            CLOSED_REFERENCES: (REAL_ROOT / CLOSED_REFERENCES).read_text(encoding="utf-8")
        }
        first = {}
        for path, (header, start, end) in SOURCE_KINDS.items():
            files[path] = header + "".join(f"{start}{text}{end}\n" for text in texts)
            first[path] = header.count("\n") + 1
        self.make_tree(files=files)
        return first

    def test_each_reference_found_in_each_source_kind(self) -> None:
        """Find every kind of reference in C, assembly, linker script, make, Python, shell."""
        first = self.real_tree(CLOSED_TEXTS)
        status, output = self.run_tool()
        self.assertEqual(status, EXIT_FAILED, output)
        for path, line in first.items():
            found = reference_lines(output, path)
            for number, text in enumerate(CLOSED_TEXTS, start=line):
                with self.subTest(path=path, text=text):
                    self.assertIn(number, found)

    def test_allowed_texts_pass(self) -> None:
        """Pass requirement IDs, public sources, the exception comments and the header lines."""
        self.real_tree(ALLOWED_TEXTS)
        self.assert_passes()

    def test_each_pattern_has_a_text(self) -> None:
        """Match at least one of the planted texts with every pattern of the file."""
        lines = (REAL_ROOT / CLOSED_REFERENCES).read_text(encoding="utf-8").splitlines()
        for pattern in lines:
            if pattern and not pattern.startswith("#"):
                with self.subTest(pattern=pattern):
                    self.assertTrue(any(re.search(pattern, text) for text in CLOSED_TEXTS))


if __name__ == "__main__":
    unittest.main()

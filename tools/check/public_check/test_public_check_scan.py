# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the scans of public_check.py: patterns, names, lines, link targets.

Run by `make test-tools` (unittest discover in this folder); fixture tree and runner in
test_public_check_base.py. Patterns are synthetic (zqopen-, zqclosed-).
"""

from __future__ import annotations

import os
import shutil
import unittest
from typing import ClassVar, Final

import public_check
from test_public_check_base import (
    CLOSED_HIT,
    CLOSED_RULE,
    CYRILLIC_WORD,
    OPEN_HIT,
    OPEN_RULE,
    SPDX,
    SPDX_HASH,
    TRADEMARK_LOWER,
    TreeCase,
)

CLEAN_COUNT: Final = "public-check: 9 files scanned, 0 binary skipped, 0 findings"


class Findings(TreeCase):
    """Each scan finds its hit in a listed file, in a path name or in a link target."""

    def test_clean_tree(self) -> None:
        """Pass a clean tree and count its files."""
        self.make_tree()
        output = self.assert_passes()
        self.assertIn(CLEAN_COUNT, output)
        self.assertIn("public-check: OK", output)

    def test_clean_tree_without_git(self) -> None:
        """Pass a clean tree without .git; leave out __pycache__/ and *.pyc."""
        self.make_tree(
            files={"tools/__pycache__/x.txt": OPEN_HIT, "tools/y.pyc": OPEN_HIT}, git=False
        )
        self.assertIn(CLEAN_COUNT, self.assert_passes())

    def test_open_pattern(self) -> None:
        """Find an open pattern in a line."""
        self.make_tree(files={"src/a.c": SPDX + f"int a; /* {OPEN_HIT} */\n"})
        self.assert_finding(f"src/a.c:4 {OPEN_RULE}")

    def test_open_pattern_case_insensitive(self) -> None:
        """Find an open pattern in upper case."""
        self.make_tree(files={"src/a.c": SPDX + OPEN_HIT.upper() + "\n"})
        self.assert_finding(f"src/a.c:4 {OPEN_RULE}")

    def test_open_pattern_without_git(self) -> None:
        """Find an open pattern in a file on disk."""
        self.make_tree(files={"src/a.c": SPDX + OPEN_HIT + "\n"}, git=False)
        self.assert_finding(f"src/a.c:4 {OPEN_RULE}")

    def test_unlisted_file_not_scanned(self) -> None:
        """Leave a file outside the list unscanned."""
        self.make_tree()
        self.assertNotIn("secret", self.assert_passes())

    def test_closed_pattern(self) -> None:
        """Find a closed pattern; name the closed file by its base name only."""
        self.make_tree(files={"src/a.c": SPDX + CLOSED_HIT + "\n"})
        output = self.assert_finding(f"src/a.c:4 {CLOSED_RULE}")
        self.assertNotIn(str(self.closed), output)

    def test_cyrillic(self) -> None:
        """Find Cyrillic letters."""
        self.make_tree(files={"src/a.c": SPDX + f"/* {CYRILLIC_WORD} */\n"})
        self.assert_finding("src/a.c:4 cyrillic")

    def test_trademark(self) -> None:
        """Find the trademark word in any case, also inside a name."""
        for word in (TRADEMARK_LOWER, TRADEMARK_LOWER.upper(), "x_" + TRADEMARK_LOWER + "_tx"):
            with self.subTest(word=word):
                shutil.rmtree(self.root, True)
                self.make_tree(files={"src/a.c": SPDX + f"int {word};\n"})
                self.assert_finding("src/a.c:4 trademark")

    def test_path_name(self) -> None:
        """Find an open pattern in a path segment, shown by its hash."""
        self.make_tree(files={f"src/{OPEN_HIT}/b.c": SPDX})
        output = self.assert_finding(f"src/{public_check.hidden(OPEN_HIT)}/b.c {OPEN_RULE}")
        self.assertIn("<sha256:", output)

    def test_path_name_closed_and_trademark(self) -> None:
        """Find a closed pattern and the trademark word in file names."""
        self.make_tree(files={f"src/{CLOSED_HIT}.txt": "x\n", f"src/{TRADEMARK_LOWER}.txt": "x\n"})
        self.assert_finding(f"src/{public_check.hidden(CLOSED_HIT + '.txt')} {CLOSED_RULE}")
        self.assert_finding(f"src/{public_check.hidden(TRADEMARK_LOWER + '.txt')} trademark")

    def test_symlink_target(self) -> None:
        """Find an open pattern in a link target on disk."""
        self.make_tree(git=False)
        os.symlink(f"../{OPEN_HIT}/x", self.root / "src" / "link")
        self.assert_finding(f"src/link link-target {OPEN_RULE}")

    def test_symlink_target_tracked(self) -> None:
        """Find a closed pattern in a tracked link target."""
        self.make_tree(git=False)
        os.symlink(f"/nowhere/{CLOSED_HIT}", self.root / "src" / "link")
        self.stage_all()
        self.assert_finding(f"src/link link-target {CLOSED_RULE}")

    def test_binary_skipped_and_counted(self) -> None:
        """Skip a file with a NUL byte and count it."""
        self.make_tree(files={"src/blob.bin": b"\x00\x01" + OPEN_HIT.encode() + b"\n"})
        output = self.assert_passes()
        self.assertIn("public-check: 10 files scanned, 1 binary skipped, 0 findings", output)

    def test_own_files_exempt_from_open_patterns_only(self) -> None:
        """Skip the open patterns, and only them, on the check's own files."""
        for own in public_check.OWN_FILES:
            with self.subTest(own=own):
                shutil.rmtree(self.root, True)
                self.make_tree(files={own: SPDX_HASH + OPEN_HIT + "\n"})
                self.assert_passes()
                for planted, rule in (
                    (CLOSED_HIT, CLOSED_RULE),
                    (CYRILLIC_WORD, "cyrillic"),
                    (TRADEMARK_LOWER, "trademark"),
                ):
                    shutil.rmtree(self.root, True)
                    self.make_tree(files={own: SPDX_HASH + "zqopen-[0-9]+\n" + planted + "\n"})
                    self.assert_finding(f"{own}:5 {rule}")

    def test_other_tool_not_exempt(self) -> None:
        """Scan another tool with the open patterns."""
        self.make_tree(files={"tools/other_check.py": SPDX_HASH + OPEN_HIT + "\n"})
        self.assert_finding(f"tools/other_check.py:4 {OPEN_RULE}")


class Patterns(unittest.TestCase):
    """POSIX bracket classes as grep -E means them in the C locale; other class names refused."""

    CASES: ClassVar[dict[str, tuple[str, str]]] = {
        "alpha": ("q", "7"), "digit": ("7", "q"), "alnum": ("7", "-"), "upper": ("Q", "7"),
        "lower": ("q", "7"), "space": ("\v", "q"), "blank": ("\t", "\f"), "punct": ("_", "q"),
        "print": (" ", "\x01"), "graph": ("~", " "), "cntrl": ("\x7f", "~"), "xdigit": ("f", "g"),
    }  # fmt: skip

    def test_each_class(self) -> None:
        """Match one character of each class and miss one outside it."""
        self.assertEqual(set(self.CASES), set(public_check.POSIX_CLASSES))
        for name, (hit, miss) in self.CASES.items():
            with self.subTest(name=name):
                regex = public_check.compile_pattern(f"^zq[[:{name}:]]zq$")
                self.assertTrue(regex.search(f"zq{hit}zq"))
                self.assertFalse(regex.search(f"zq{miss}zq"))

    def test_ascii_only(self) -> None:
        """Match ASCII only: the Kelvin sign is no letter and no k."""
        kelvin = chr(0x212A)
        self.assertFalse(public_check.compile_pattern("^[[:alpha:]]$").search(kelvin))
        self.assertFalse(public_check.compile_pattern("^k$").search(kelvin))

    def test_negated_and_mixed(self) -> None:
        """Translate classes inside a negated bracket with two classes."""
        regex = public_check.compile_pattern("^[^[:digit:][:space:]]+$")
        self.assertTrue(regex.search("abc"))
        self.assertFalse(regex.search("a 1"))


class PatternRefusals(TreeCase):
    """A pattern file with another class name is refused."""

    def test_other_class_refused(self) -> None:
        """Refuse another class name in the closed file."""
        for name in ("word", "foo", "ALPHA"):
            with self.subTest(name=name):
                self.closed.write_text(f"# closed\n\nzq[[:{name}:]]\n")
                shutil.rmtree(self.root, True)
                self.make_tree()
                self.assert_refused("closed.txt:3: a POSIX class other than")

    def test_other_class_refused_open(self) -> None:
        """Refuse another class name in the open pattern file."""
        self.make_tree(files={"tools/config/leak-patterns.txt": "# open\nzq[[:nope:]]\n"})
        self.assert_refused("tools/config/leak-patterns.txt:2: a POSIX class other than")


if __name__ == "__main__":
    unittest.main()

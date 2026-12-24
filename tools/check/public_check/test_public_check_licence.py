# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Tests of the licence check of public_check.py: LICENSE, NOTICE, header lines, Unity MIT.

Run by `make test-tools` (unittest discover in this folder); fixture tree and runner in
test_public_check_base.py.
"""

from __future__ import annotations

import os
import shutil
import unittest
from typing import Final

from test_public_check_base import SPDX, SPDX_HASH, TreeCase

HEADER_MISSING: Final = "header-missing (the 3 header lines do not start the file)"
LLVM: Final = "SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception"
SPDX_MISSING: Final = f"spdx-missing (no line '{LLVM}' in 3 lines)"
NOT_LISTED: Final = "licence-missing (not in the public paths)"
VECTORS: Final = "tests/lib/udiv_vectors_compiler_rt.h"
LINES: Final = SPDX_HASH.splitlines(keepends=True)


class Licence(TreeCase):
    """Licence files in the set, the three header lines per own source, MIT in tests/unity/."""

    def test_header_missing(self) -> None:
        """Find each own source kind without its header lines."""
        for path in (
            "src/b.c", "src/b.h", "src/b.S", "src/b.py", "src/b.sh", "src/b.mk", "src/b.ld",
            "src/b.awk", "src/b.toml", "src/Makefile",
        ):  # fmt: skip
            with self.subTest(path=path):
                shutil.rmtree(self.root, True)
                self.make_tree(files={path: "/* no licence line */\nint b;\n"})
                self.assert_finding(f"{path} {HEADER_MISSING}")

    def test_header_incomplete_or_out_of_order(self) -> None:
        """Find a header with a line left out, two lines swapped, or in the one-line form."""
        old_c = "/* SPDX-License-Identifier: Apache-2.0 */\n"
        for text in (
            LINES[1] + LINES[2],
            LINES[0] + LINES[2],
            LINES[0] + LINES[1],
            LINES[1] + LINES[0] + LINES[2],
            LINES[0] + LINES[2] + LINES[1],
            LINES[1],
            "#!/usr/bin/env python3\n" + LINES[1],
        ):
            with self.subTest(text=text):
                shutil.rmtree(self.root, True)
                self.make_tree(files={"src/b.py": text + "x = 1\n"})
                self.assert_finding(f"src/b.py {HEADER_MISSING}")
        shutil.rmtree(self.root, True)
        self.make_tree(files={"src/b.c": old_c + "int b;\n"})
        self.assert_finding(f"src/b.c {HEADER_MISSING}")

    def test_header_not_at_the_start(self) -> None:
        """Find a header after another first line than a shebang, or with a line between."""
        for text in (
            "\n" + SPDX_HASH,
            "# x\n" + SPDX_HASH,
            "#!/bin/sh\n# x\n" + SPDX_HASH,
            LINES[0] + LINES[1] + "#\n" + LINES[2],
        ):
            with self.subTest(text=text):
                shutil.rmtree(self.root, True)
                self.make_tree(files={"src/b.sh": text + "echo b\n"})
                self.assert_finding(f"src/b.sh {HEADER_MISSING}")

    def test_header_other_text(self) -> None:
        """Find a header line with other text: another year or holder, licence, project line."""
        for old, new in (
            ("2026", "2025"),
            ("Konstantin Tarandevich", "Someone Else"),
            ("Apache-2.0", "MIT"),
            ("Apache-2.0", "Apache-2.0 WITH LLVM-exception"),
            ("Part 7 End System", "Part 7"),
        ):
            with self.subTest(new=new):
                shutil.rmtree(self.root, True)
                self.make_tree(files={"src/b.c": SPDX.replace(old, new, 1) + "int b;\n"})
                self.assert_finding(f"src/b.c {HEADER_MISSING}")

    def test_header_outside_a_comment(self) -> None:
        """Find header lines that are not comment lines."""
        for text in (
            "".join(line[2:] for line in LINES),
            "".join("x = 1  " + line for line in LINES),
        ):
            with self.subTest(text=text):
                shutil.rmtree(self.root, True)
                self.make_tree(files={"src/b.py": text})
                self.assert_finding(f"src/b.py {HEADER_MISSING}")

    def test_header_other_form(self) -> None:
        """Find a header in the form of another kind, with other comment marks or blanks."""
        for path, text in (
            ("src/b.c", SPDX_HASH),
            ("src/b.ld", "#!/bin/sh\n" + SPDX),
            ("src/b.py", SPDX),
            ("src/b.c", SPDX_HASH.replace("# ", "// ")),
            ("src/b.c", SPDX.replace(" */", "")),
            ("src/b.c", SPDX.replace(" * ", "** ")),
            ("src/b.S", SPDX.replace("/* ", "  /* ")),
            ("src/b.mk", SPDX_HASH.replace("# ", "#  ")),
            ("src/b.sh", SPDX_HASH.replace("\n", " \n")),
        ):
            with self.subTest(path=path, text=text):
                shutil.rmtree(self.root, True)
                self.make_tree(files={path: text + "x\n"})
                self.assert_finding(f"{path} {HEADER_MISSING}")

    def test_header_forms_accepted(self) -> None:
        """Pass each kind in its form, a shebang first, a text file and a fixture."""
        self.make_tree(
            files={
                "src/b.py": "#!/usr/bin/env python3\n" + SPDX_HASH + "x = 1\n",
                "src/c.h": SPDX + "int c;\n",
                "src/d.mk": SPDX_HASH + "D = 1\n",
                "src/e.S": SPDX + "\tnop\n",
                "src/f.txt": "no licence line needed\n",
                "tools/check/trace_check/testdata/g.c": "fixture without a licence line\n",
            }
        )
        self.assert_passes()

    def test_other_holder_file(self) -> None:
        """Pass the compiler-rt vectors with their own SPDX line alone, find them without it."""
        self.make_tree(files={VECTORS: "/*\n * " + LLVM + "\n */\n"})
        self.assert_passes()
        for text in (
            "/* SPDX-License-Identifier: Apache-2.0 */\n",
            SPDX,
            "/*\n * " + LLVM.replace("LLVM", "OTHER") + "\n */\n",
            "/*\n *\n *\n * " + LLVM + "\n */\n",
        ):
            with self.subTest(text=text):
                shutil.rmtree(self.root, True)
                self.make_tree(files={VECTORS: text})
                self.assert_finding(f"{VECTORS} {SPDX_MISSING}")

    def test_licence_files_missing(self) -> None:
        """Find LICENSE or NOTICE missing from the list."""
        self.make_tree(files={"LICENSE": None}, listed=["src/", "tests/", "tools/", "NOTICE"])
        self.assert_finding(f"LICENSE {NOT_LISTED}")
        shutil.rmtree(self.root)
        self.make_tree(listed=["src/", "tests/", "tools/", "LICENSE"])
        self.assert_finding(f"NOTICE {NOT_LISTED}")

    def test_licence_files_empty_or_link(self) -> None:
        """Find an empty licence file and one that is a link."""
        for name in ("LICENSE", "NOTICE"):
            with self.subTest(name=name):
                shutil.rmtree(self.root, True)
                self.make_tree(files={name: ""})
                self.assert_finding(f"{name} licence-invalid (empty or not a regular file)")
                shutil.rmtree(self.root, True)
                self.make_tree(files={name: None}, git=False)
                os.symlink("README", self.root / name)
                self.stage_all()
                self.assert_finding(f"{name} licence-invalid (empty or not a regular file)")

    def test_unity_mit(self) -> None:
        """Find a Unity source without the MIT licence and a missing Unity LICENSE.txt."""
        self.make_tree(files={"tests/unity/unity.h": "/* Unity, no licence */\n"})
        self.assert_finding("tests/unity/unity.h licence-mit (no MIT licence in 30 lines)")
        shutil.rmtree(self.root)
        self.make_tree(files={"tests/unity/LICENSE.txt": None})
        self.assert_finding(f"tests/unity/LICENSE.txt {NOT_LISTED}")


if __name__ == "__main__":
    unittest.main()

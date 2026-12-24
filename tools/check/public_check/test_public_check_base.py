# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
"""Fixture tree and tool runner of the tests of public_check.py (`make test-tools`).

Holds no test itself: the test files test_public_check*.py import TreeCase. Every test builds a
temporary tree, with a git index or without .git (as in a copy without history); gitleaks
is a fake script via $GITLEAKS except in the test of the real one (skipped when it is not
installed). Patterns are synthetic; the trademark word and Cyrillic letters are built from code
points, the planted hits by concatenation, so that no file of the repository holds them. Exit
statuses as documented by the tool (kept command line contract): 0 pass, 1 a finding or a
refused input, 2 a usage error.
"""

from __future__ import annotations

import contextlib
import io
import os
import shutil
import subprocess
import tempfile
import unittest
from collections.abc import Sequence
from pathlib import Path
from typing import Final, NamedTuple
from unittest import mock

import public_check

EXIT_PASS: Final = 0
EXIT_FAILED: Final = 1
EXIT_USAGE: Final = 2

OPEN_HIT: Final = "zqopen-" + "42"
CLOSED_HIT: Final = "zqclosed-" + "abc"
REFERENCE_HIT: Final = "Zqref-" + "7"
CYRILLIC_WORD: Final = "".join(chr(code) for code in (0x0416, 0x0443, 0x043A))
TRADEMARK_LOWER: Final = "".join(chr(code) for code in (0x61, 0x66, 0x64, 0x78))
# The three header lines of an own file in the /* */ and the # form (text lines 1 to 3).
SPDX: Final = (
    "/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich\n"
    " * SPDX-License-Identifier: Apache-2.0\n"
    " * softes664: ARINC 664 Part 7 End System */\n"
)
SPDX_HASH: Final = (
    "# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich\n"
    "# SPDX-License-Identifier: Apache-2.0\n"
    "# softes664: ARINC 664 Part 7 End System\n"
)
REAL_ROOT: Final = Path(__file__).resolve().parents[3]
OPEN_RULE: Final = "open-pattern (tools/config/leak-patterns.txt:2)"
CLOSED_RULE: Final = "closed-pattern (closed.txt:2)"
REFERENCE_RULE: Final = "closed-reference (tools/config/closed-references.txt:2)"
DEFAULT_LIST: Final = ("src/", "tests/", "tools/", "LICENSE", "NOTICE", "public-paths.txt")

# The fake gitleaks: logs its arguments, the staged file names, the configuration and the size of
# the ignore file; with $FAKE_GITLEAKS_EXIT set it writes $FAKE_GITLEAKS_REPORT as the report ("-":
# none) and exits with that status, else it reports one finding in the file $FAKE_GITLEAKS_FIND
# when that is set.
FAKE_GITLEAKS: Final = """#!/bin/sh
printf '%s\\n' "$*" >> "$FAKE_GITLEAKS_LOG"
report=
config=
ignore=
for arg in "$@"; do dir=$arg; done
while [ $# -gt 0 ]; do
  case $1 in
    --report-path) report=$2; shift 2;;
    --config) config=$2; shift 2;;
    --gitleaks-ignore-path) ignore=$2; shift 2;;
    *) shift;;
  esac
done
(cd "$dir" && find . \\( -type f -o -type l \\) | sort) > "$FAKE_GITLEAKS_LOG.files"
cat "$config" > "$FAKE_GITLEAKS_LOG.config"
wc -c < "$ignore" > "$FAKE_GITLEAKS_LOG.ignore"
if [ -n "$FAKE_GITLEAKS_EXIT" ]; then
  if [ "$FAKE_GITLEAKS_REPORT" != "-" ]; then printf '%s' "$FAKE_GITLEAKS_REPORT" > "$report"; fi
  exit "$FAKE_GITLEAKS_EXIT"
fi
if [ -n "$FAKE_GITLEAKS_FIND" ]; then
  printf '[{"RuleID":"fake-rule","StartLine":3,"File":"%s/%s","Secret":"REDACTED"}]' \\
    "$dir" "$FAKE_GITLEAKS_FIND" > "$report"
  exit 1
fi
printf '[]' > "$report"
exit 0
"""


def running_as_root() -> bool:
    """Return True when the tests run as root, who reads a folder or file of mode 000."""
    return hasattr(os, "geteuid") and os.geteuid() == 0


class ToolRun(NamedTuple):
    """The exit status and the output (stdout, then stderr) of one run of the tool."""

    status: int
    output: str


class TreeCase(unittest.TestCase):
    """Base of the tests: a temporary tree, a closed pattern file, the fake gitleaks, the runner."""

    tmp: Path
    root: Path
    closed: Path
    gitleaks_log: Path

    def setUp(self) -> None:
        """Create the temporary folder, the closed pattern file and the fake gitleaks."""
        self.tmp = Path(tempfile.mkdtemp()).resolve()
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.root = self.tmp / "repo"
        self.closed = self.tmp / "closed.txt"
        self.closed.write_text("# closed patterns of the test\nzqclosed-[a-z]+\n")
        bin_dir = self.tmp / "bin"
        bin_dir.mkdir()
        fake = bin_dir / "gitleaks"
        fake.write_text(FAKE_GITLEAKS)
        fake.chmod(0o755)
        self.gitleaks_log = self.tmp / "gitleaks.log"
        patcher = mock.patch.dict(
            os.environ, {"GITLEAKS": str(fake), "FAKE_GITLEAKS_LOG": str(self.gitleaks_log)}
        )
        patcher.start()
        self.addCleanup(patcher.stop)
        for name in ("FAKE_GITLEAKS_FIND", "FAKE_GITLEAKS_EXIT", "FAKE_GITLEAKS_REPORT"):
            os.environ.pop(name, None)

    def make_tree(
        self,
        files: dict[str, str | bytes | None] | None = None,
        listed: Sequence[str] = DEFAULT_LIST,
        git: bool = True,
        untracked: tuple[str, ...] = (),
    ) -> Path:
        """Write the base tree with *files* over it, the list of *listed*, and stage it (*git*).

        A file of *files* is text, bytes, or None (left out of the base set).
        """
        base: dict[str, str | bytes | None] = {
            "LICENSE": "Apache License\n",
            "NOTICE": "Notice.\n",
            "src/a.c": SPDX + "int a;\n",
            "src/run.sh": "#!/bin/sh\n" + SPDX_HASH + "echo run\n",
            "tests/unity/unity.c": "/* Unity\n   SPDX-License-Identifier: MIT\n*/\n",
            "tests/unity/LICENSE.txt": "The MIT License (MIT)\n",
            "tools/config/leak-patterns.txt": "# open patterns\nzqopen-[0-9]+\n",
            "tools/config/closed-references.txt": "# closed references\nZqref-[0-9]+\n",
            "secret/private.txt": OPEN_HIT + "\n",
        }
        base.update(files or {})
        base["public-paths.txt"] = "# list of the test\n\n" + "".join(
            entry + "\n" for entry in listed
        )
        self.root.mkdir()
        for path, content in base.items():
            self.write_file(path, content)
        if git:
            self.stage_all()
            for path in untracked:
                self.git("rm", "--cached", "--quiet", "--", path)
        return self.root

    def write_file(self, path: str, content: str | bytes | None) -> None:
        """Write one file of the tree; None writes nothing."""
        if content is None:
            return
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        if isinstance(content, bytes):
            target.write_bytes(content)
        else:
            target.write_text(content, encoding="utf-8")

    def git(self, *args: str) -> None:
        """Run git in the tree; a failure fails the test."""
        subprocess.run(["git", "-C", str(self.root), *args], check=True, capture_output=True)

    def stage_all(self) -> None:
        """Create the git repository of the tree and stage every file (ignored ones too)."""
        self.git("init", "--quiet")
        self.git("add", "--all", "--force")

    def staged_files(self) -> list[str]:
        """Return the file names the fake gitleaks saw in its copy of the set (`./path`)."""
        return Path(str(self.gitleaks_log) + ".files").read_text().split()

    def run_tool(self, *extra: str, closed: bool | Path = True) -> ToolRun:
        """Run main() on the tree; *closed* True: the test's closed file, False: none, or a path.

        The output never holds a planted hit.
        """
        argv = ["--root", str(self.root)]
        if closed is True:
            argv += ["--closed", str(self.closed)]
        elif closed:
            argv += ["--closed", str(closed)]
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = public_check.main(argv + list(extra))
        output = out.getvalue() + err.getvalue()
        for secret in (
            OPEN_HIT,
            CLOSED_HIT,
            REFERENCE_HIT,
            CYRILLIC_WORD,
            TRADEMARK_LOWER,
            TRADEMARK_LOWER.upper(),
        ):
            self.assertNotIn(secret, output)
        return ToolRun(status, output)

    def assert_passes(self, *extra: str, closed: bool | Path = True) -> str:
        """Assert that the run passes; return its output."""
        status, output = self.run_tool(*extra, closed=closed)
        self.assertEqual(status, EXIT_PASS, output)
        return output

    def assert_refused(self, cause: str, *extra: str, closed: bool | Path = True) -> None:
        """Assert that the run is refused with *cause* in its refusal line."""
        status, output = self.run_tool(*extra, closed=closed)
        self.assertEqual(status, EXIT_FAILED, output)
        self.assertIn("public-check: refused: ", output)
        self.assertIn(cause, output)

    def assert_finding(self, line: str, *extra: str, closed: bool | Path = True) -> str:
        """Assert that the run fails with the finding *line*; return its output."""
        status, output = self.run_tool(*extra, closed=closed)
        self.assertEqual(status, EXIT_FAILED, output)
        self.assertIn(line, output.splitlines())
        self.assertIn("public-check: FAILED", output)
        return output
